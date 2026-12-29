#include "crash.h"
#define COBJMACROS
#include "imgdec.h"
#include "preview_core.h"
#include <windows.h>
#include <wincodec.h>
#include <cui/cui_render.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* The GUIDs are written out here so the exe needs no extra import library. */
static const GUID K_CLSID_FACTORY = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID K_IID_FACTORY = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID K_FMT_PBGRA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } };
static const GUID K_FMT_RGBA = { 0xf5c7ad2d, 0x6a8d, 0x43dd, { 0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9 } };

struct imgdec_job {
    volatile LONG refs;    /* the window and the thread each hold one */
    volatile LONG state;   /* 0 running, 1 done, -1 failed */
    char path[FS_PATH_MAX];
    IStream *stream;
    HWND hwnd;
    HANDLE next;
    volatile LONG stop, wanted;
    UINT frame, frames, delay, repeats;
    int box_w, box_h;
    unsigned char *rgba;
    int w, h, src_w, src_h;
    bool has_alpha;
};

static void unref(imgdec_job *j) {
    if (InterlockedDecrement(&j->refs) == 0) { if (j->stream) IStream_Release(j->stream);
        if (j->next) CloseHandle(j->next);
        free(j->rgba); free(j); }
}

#define REL(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

/* The window thread has already initialized COM. WIC accepts straight RGBA
 * as an input bitmap and handles the PNG encoder's native channel order. */
bool cui_write_png(const char *path, const void *rgba, int width, int height, int stride) {
    static const GUID png = { 0x1b7cfaf4, 0x713f, 0x473c, { 0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf } };
    wchar_t file[32768];
    if (!path || !rgba || width <= 0 || height <= 0 || stride <= 0 || width > stride / 4 ||
        (UINT)height > UINT_MAX / (UINT)stride) return false;
    /* CUI passes the CRT's getenv pointer verbatim. Only app paths are UTF-8. */
    if (path == getenv("CUI_SCREENSHOT")) {
        DWORD n = GetEnvironmentVariableW(L"CUI_SCREENSHOT", file, 32768);
        if (!n || n >= 32768) return false;
        if (n >= MAX_PATH) {
            int cap = (int)n * 3 + 1;
            char *utf8 = malloc(cap);
            bool ok = utf8 && fs_w_to_u8(file, utf8, cap) && fs_u8_to_w_long(utf8, file, 32768);
            free(utf8);
            if (!ok) return false;
        }
    } else if (fs_u8_to_w_long(path, file, 32768) <= 0) return false;
    IWICImagingFactory *fac = NULL;
    IWICStream *out = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IWICBitmap *bitmap = NULL;
    bool ok = SUCCEEDED(CoCreateInstance(&K_CLSID_FACTORY, NULL, CLSCTX_INPROC_SERVER, &K_IID_FACTORY, (void **)&fac))
        && SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(fac, width, height, &K_FMT_RGBA,
                      stride, (UINT)stride * height, (BYTE *)rgba, &bitmap))
        && SUCCEEDED(IWICImagingFactory_CreateEncoder(fac, &png, NULL, &enc))
        && SUCCEEDED(IWICImagingFactory_CreateStream(fac, &out))
        && SUCCEEDED(IWICStream_InitializeFromFilename(out, file, GENERIC_WRITE))
        && SUCCEEDED(IWICBitmapEncoder_Initialize(enc, (IStream *)out, WICBitmapEncoderNoCache))
        && SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(enc, &frame, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bitmap, NULL))
        && SUCCEEDED(IWICBitmapFrameEncode_Commit(frame))
        && SUCCEEDED(IWICBitmapEncoder_Commit(enc));
    REL(frame); REL(enc); REL(out); REL(bitmap); REL(fac);
    return ok;
}

static UINT property(IWICMetadataQueryReader *q, const wchar_t *path) {
    PROPVARIANT v = {0};
    if (!q || FAILED(IWICMetadataQueryReader_GetMetadataByName(q, path, &v))) return 0;
    UINT n = v.vt == VT_UI1 ? v.bVal : v.vt == VT_UI2 ? v.uiVal : v.vt == VT_UI4 ? v.ulVal : 0;
    PropVariantClear(&v);
    return n;
}

static UINT gif_repeats(IWICMetadataQueryReader *q) {
    PROPVARIANT v={0};
    UINT repeats=0;  /* Without a loop extension, play just once. */
    if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q,L"/appext/application",&v)) &&
        v.vt==(VT_VECTOR|VT_UI1) && v.caub.cElems==11 && !memcmp(v.caub.pElems,"NETSCAPE2.0",11)) {
        PropVariantClear(&v);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(q,L"/appext/Data",&v)) &&
            v.vt==(VT_VECTOR|VT_UI1) && v.caub.cElems>=4) {
            const BYTE *p=v.caub.pElems;
            if (p[0]==3 && p[1]==1) {
                repeats=p[2] | (p[3]<<8);
                if (!repeats) repeats=UINT_MAX;
            }
        }
    }
    PropVariantClear(&v);
    return repeats;
}

/* WIC on older Windows does not publish PNG eXIf. Walk chunk headers,
 * skipping pixel data. The TIFF offsets are relative to the eXIf payload. */
static UINT png_orientation(IStream *s) {
    BYTE b[12];
    if (!preview_at(s,0,b,8) || memcmp(b,"\x89PNG\r\n\x1a\n",8)) return 0;
    uint64_t size = preview_bytes(s);
    for (uint64_t at=8; at+12<=size;) {
        if (!preview_at(s,at,b,8)) break;
        DWORD n; memcpy(&n,b,4); n=_byteswap_ulong(n);
        if (at+12+n>size) break;
        if (!memcmp(b+4,"eXIf",4)) {
            at+=8;
            if (n<10 || !preview_at(s,at,b,8)) break;
            bool be = b[0]=='M';
            DWORD off; memcpy(&off,b+4,4);
            if (be) off=_byteswap_ulong(off);
            if (off>n-2 || !preview_at(s,at+off,b,2)) break;
            unsigned count = b[be] | b[!be]<<8;
            for (off+=2; count-- && n-off>=12; off+=12) {
                if (!preview_at(s,at+off,b,12)) break;
                if (b[be]==0x12 && b[!be]==1) return b[8+be];
            }
            break;
        }
        at+=12+n;
    }
    return 0;
}

/* Convert through premultiplied pixels while scaling. Rotate the small
 * result so a portrait phone photograph never needs a full-size copy. */
static bool pixels(IWICImagingFactory *fac,IWICBitmapFrameDecode *frame,UINT sw,UINT sh,
                   UINT w,UINT h,UINT orientation,BYTE *dst) {
    static const BYTE transform[] = {0,0,8,2,16,9,1,17,3};
    IWICFormatConverter *pm=NULL,*rgba=NULL;
    IWICBitmapScaler *scaler=NULL;
    IWICBitmapFlipRotator *rot=NULL;
    IWICBitmap *bitmap=NULL;
    IWICBitmapSource *src=(IWICBitmapSource *)frame;
    bool ok=false;
    UINT tw=orientation>=5?h:w, th=orientation>=5?w:h;
    if (tw!=sw || th!=sh) {
        if (FAILED(IWICImagingFactory_CreateFormatConverter(fac,&pm)) ||
            FAILED(IWICFormatConverter_Initialize(pm,src,&K_FMT_PBGRA,0,NULL,0,0)) ||
            FAILED(IWICImagingFactory_CreateBitmapScaler(fac,&scaler)) ||
            FAILED(IWICBitmapScaler_Initialize(scaler,(IWICBitmapSource *)pm,tw,th,WICBitmapInterpolationModeFant))) goto done;
        src=(IWICBitmapSource *)scaler;
    }
    if (orientation>1) {
        /* A rotator requests columns and reversed rows. Materialize just the
         * scaled bitmap once, or a sequential codec can restart for each row. */
        if (FAILED(IWICImagingFactory_CreateBitmapFromSource(fac,src,WICBitmapCacheOnLoad,&bitmap)) ||
            FAILED(IWICImagingFactory_CreateBitmapFlipRotator(fac,&rot)) ||
            FAILED(IWICBitmapFlipRotator_Initialize(rot,(IWICBitmapSource *)bitmap,transform[orientation]))) goto done;
        src=(IWICBitmapSource *)rot;
    }
    ok=SUCCEEDED(IWICImagingFactory_CreateFormatConverter(fac,&rgba)) &&
       SUCCEEDED(IWICFormatConverter_Initialize(rgba,src,&K_FMT_RGBA,0,NULL,0,0)) &&
       SUCCEEDED(IWICFormatConverter_CopyPixels(rgba,NULL,w*4,w*h*4,dst));
done:
    REL(rgba); REL(rot); REL(bitmap); REL(scaler); REL(pm);
    return ok;
}

static void publish(imgdec_job *j, LONG state) {
    InterlockedExchange(&j->state,state);
    if (j->hwnd && !j->stop) PostMessageW(j->hwnd,WM_DFM_PREVIEW,0,0);
}

static bool decode(imgdec_job *j) {
    IWICImagingFactory *fac=NULL;
    IWICBitmapDecoder *dec=NULL;
    IWICBitmapFrameDecode *frame=NULL;
    IWICMetadataQueryReader *q=NULL;
    UINT cw=0,ch=0,orientation=0,index=0;
    BYTE *previous=NULL,*tile=NULL;
    bool ok=false;
    const char *ext=fs_ext_of(j->path);
    bool gif=!_stricmp(ext,"gif"), webp=!_stricmp(ext,"webp");
    if (!preview_read_open(j->stream,j->path,j->hwnd) ||
        FAILED(CoCreateInstance(&K_CLSID_FACTORY,NULL,CLSCTX_INPROC_SERVER,&K_IID_FACTORY,(void **)&fac)) ||
        FAILED(IWICImagingFactory_CreateDecoderFromStream(fac,j->stream,NULL,WICDecodeMetadataCacheOnDemand,&dec))) goto done;
    j->frames=1;
    if (j->hwnd && (gif || webp)) IWICBitmapDecoder_GetFrameCount(dec,&j->frames);
    if ((gif || j->frames>1) && SUCCEEDED(IWICBitmapDecoder_GetMetadataQueryReader(dec,&q))) {
        if (gif) {
            cw=property(q,L"/logscrdesc/Width"); ch=property(q,L"/logscrdesc/Height");
            if (j->frames>1) j->repeats=gif_repeats(q);
        } else {
            UINT loops = property(q, L"/ANIM/LoopCount");
            j->repeats = loops ? loops - 1 : UINT_MAX;
        }
        REL(q);
    }
    for (;;) {
        UINT sw,sh;
        if (j->stop || FAILED(IWICBitmapDecoder_GetFrame(dec,index,&frame)) ||
            FAILED(IWICBitmapFrameDecode_GetSize(frame,&sw,&sh)) || !sw || !sh || sw>65536 || sh>65536) goto done;
        IWICBitmapFrameDecode_GetMetadataQueryReader(frame,&q);
        if (!j->rgba) {
            orientation=property(q,L"/app1/ifd/{ushort=274}");
            if (!orientation) orientation=property(q,L"/ifd/{ushort=274}");
            if (!orientation && !_stricmp(ext,"png")) orientation=png_orientation(j->stream);
            if (orientation>8 || gif || j->frames>1) orientation=0;
            if (!cw || !ch) { cw=sw; ch=sh; }
            j->src_w=orientation>=5?ch:cw; j->src_h=orientation>=5?cw:ch;
            double scale=fmin(1.0, fmin((double)j->box_w/j->src_w,(double)j->box_h/j->src_h));
            j->w=(int)fmax(1,floor(j->src_w*scale+0.5));
            j->h=(int)fmax(1,floor(j->src_h*scale+0.5));
            j->rgba=calloc((size_t)j->w*j->h,4);
            if (j->frames>1) j->next=CreateEventW(NULL,FALSE,FALSE,NULL);
            if (!j->rgba || (j->frames>1 && !j->next)) goto done;
        }
        UINT w=j->w,h=j->h,x=0,y=0,tw=w,th=h,disposal=0;
        size_t bytes=(size_t)w*h*4;
        if (gif) {
            UINT left=property(q,L"/imgdesc/Left"),top=property(q,L"/imgdesc/Top");
            if (left+sw>cw || top+sh>ch) goto done;
            x=left*w/cw; y=top*h/ch;
            tw=(left+sw)*w/cw-x; th=(top+sh)*h/ch-y;
            disposal=property(q,L"/grctlext/Disposal");
            if (!index) memset(j->rgba,0,bytes);
            if (disposal==3) {
                if (!previous) previous=malloc(bytes);
                if (!previous) goto done;
                memcpy(previous,j->rgba,bytes);
            }
            if (!tile) tile=malloc(bytes);
            if (!tile) goto done;
        }
        /* Microsoft WebP returns complete composited canvas frames, even
         * for a one-pixel ANMF patch. WIC GIF returns just the local tile. */
        if (tw && th && !pixels(fac,frame,sw,sh,tw,th,orientation,gif?tile:j->rgba)) goto done;
        if (gif) for (UINT v=0; v<th; ++v) for (UINT u=0; u<tw; ++u) {
            BYTE *p=tile+4*(v*tw+u);
            if (p[3]) memcpy(j->rgba+4*((y+v)*w+x+u),p,4);
        }
        j->delay=gif?10*property(q,L"/grctlext/Delay"):property(q,L"/ANMF/FrameDuration");
        if (j->delay<10) j->delay=100;
        REL(q); REL(frame);
        if (j->stop) goto done;
        if (index==(UINT)j->wanted) {
            j->frame=index; j->has_alpha=false;
            for (size_t i=3;i<bytes;i+=4) if (j->rgba[i]!=255) { j->has_alpha=true; break; }
            if (j->frames<=1) { ok=true; break; }
            publish(j,1);
            WaitForSingleObject(j->next,INFINITE);
            if (j->stop) goto done;
        }
        if (disposal==2) for (UINT v=0;v<th;++v) memset(j->rgba+4*((y+v)*w+x),0,4*tw);
        if (disposal==3) memcpy(j->rgba,previous,bytes);
        /* Windows WebP can walk every remaining frame before a backward
         * seek. Restart its decoder at the beginning instead. */
        if (webp && (UINT)j->wanted < index) {
            REL(dec);
            if (FAILED(IStream_Seek(j->stream, (LARGE_INTEGER){0}, STREAM_SEEK_SET, NULL)) ||
                FAILED(IWICImagingFactory_CreateDecoderFromStream(fac,j->stream,NULL,WICDecodeMetadataCacheOnDemand,&dec))) goto done;
        }
        index=!gif?(UINT)j->wanted:index>=(UINT)j->wanted?0:index+1;
    }
done:
    free(previous); free(tile);
    REL(q); REL(frame); REL(dec); REL(fac);
    return ok;
}

static unsigned __stdcall run(void *arg) {
    crash_thread_init();
    imgdec_job *j=arg;
    HRESULT com=CoInitializeEx(NULL,COINIT_MULTITHREADED);
    bool ok=SUCCEEDED(com) && decode(j);
    preview_cancel(j->stream);
    if (SUCCEEDED(com)) CoUninitialize();
    publish(j,ok?1:-1);
    unref(j);
    return 0;
}
imgdec_job *imgdec_preview(const char *path,int w,int h,void *hwnd) {
    imgdec_job *j=calloc(1,sizeof *j);
    if (!j) return NULL;
    j->refs=1;
    if (strlen(path)>=sizeof j->path || !(j->stream=preview_stream())) { unref(j); return NULL; }
    strcpy_s(j->path,sizeof j->path,path);
    j->hwnd=hwnd; j->box_w=w; j->box_h=h;
    j->refs=2;
    uintptr_t t=_beginthreadex(NULL,0,run,j,0,NULL);
    if (!t) { j->refs=1; unref(j); return NULL; }
    SetThreadPriority((HANDLE)t,THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle((HANDLE)t);
    return j;
}
imgdec_job *imgdec_start(const char *path,int w,int h) { return imgdec_preview(path,w,h,NULL); }
int imgdec_poll(imgdec_job *j,imgdec_result *out) {
    LONG state=j?j->state:-1;
    if (state==1 && out) *out=(imgdec_result){j->rgba,j->w,j->h,j->src_w,j->src_h,
                                              j->frames,j->frame,j->delay,j->repeats,j->has_alpha};
    return (int)state;
}
void imgdec_frame(imgdec_job *j,unsigned frame) {
    if (!j || j->state!=1 || frame>=j->frames) return;
    InterlockedExchange(&j->state,0);
    InterlockedExchange(&j->wanted,frame);
    SetEvent(j->next);
}
void imgdec_release(imgdec_job *j) {
    if (!j) return;
    InterlockedExchange(&j->stop,1);
    preview_cancel(j->stream);
    if (j->next) SetEvent(j->next);
    unref(j);
}
