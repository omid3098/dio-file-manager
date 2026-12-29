/* This translation unit runs only in --preview-helper. The command reader
 * never touches COM. The MTA decoder thread owns the document and engine. */
#define COBJMACROS
#include "preview_helper.h"
#include <roapi.h>
#include <wincodec.h>
#include <d3d11.h>
#include <shcore.h>
#include <windows.data.pdf.h>
#include <windows.data.pdf.interop.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <mferror.h>
#include <propsys.h>
#include <propkey.h>
#include <propvarutil.h>
#include <math.h>
#include <stdlib.h>

#define C(o,m,...) ((o)->lpVtbl->m(o, ##__VA_ARGS__))
#define R(o) do { if (o) { IUnknown_Release((IUnknown *)(o)); (o)=NULL; } } while (0)
#define Q(o,i,p) IUnknown_QueryInterface((IUnknown *)(o),i,(void **)(p))
#define TRY(x) do { hr=(x); if (FAILED(hr)) goto done; } while (0)
#define LOAD(dll,func,...) HRESULT (WINAPI *func)(__VA_ARGS__)=(dll)?(void *)GetProcAddress(dll,#func):NULL; if (!func) return E_NOTIMPL

static HMODULE library(const wchar_t *name) {
    return LoadLibraryExW(name,NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
}
static preview_shared *shared;
static preview_request request;
static HANDLE wake;
static IStream *stream;
static HMODULE com,mf;
static int slot;
static int reserve(void) {
    for (int n=0;n<2;n++) {
        slot^=1;
        if (!InterlockedCompareExchange(&shared->busy[slot],1,0)) return slot;
    }
    return -1;
}

typedef __x_ABI_CWindows_CData_CPdf_CIPdfDocumentStatics Statics;
typedef __x_ABI_CWindows_CData_CPdf_CIPdfDocument Doc;
typedef __x_ABI_CWindows_CData_CPdf_CIPdfPage Page;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream RandomStream;
typedef __x_ABI_CWindows_CFoundation_CIClosable Closable;
typedef __FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument Load;
static const GUID clsStatics={0x433a0b5f,0xc007,0x4788,{0x90,0xf2,8,0x14,0x3d,0x92,0x25,0x99}};
static const GUID clsStream={0x905a0fe1,0xbc53,0x11df,{0x8c,0x49,0,0x1e,0x4f,0xc6,0x86,0xda}};
static const GUID clsClose={0x30d5a829,0x7fa4,0x4026,{0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e}};
static const GUID clsAsync={0x36,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID dxDevice={0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
static const GUID dxSurface={0xcafcb56c,0x6ac3,0x4889,{0xbf,0x47,0x9e,0x23,0xbb,0xd2,0x60,0xec}};
static const GUID context5={0x7836d248,0x68cc,0x4df6,{0xb9,0xe8,0xde,0x99,0x1b,0xf6,0x2e,0xb7}};
static Doc *doc;
static RandomStream *ras;
static ID3D11Device *device;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *target,*cpu;
static ID2D1DeviceContext *dc;
static IPdfRendererNative *renderer;
static IUnknown *dc5,*svg;
static D2D_SIZE_F viewport;
static preview_reply cached;
static preview_control crop;

static void close_obj(void *obj) {
    Closable *c=NULL;
    if (obj && SUCCEEDED(Q(obj,&clsClose,&c))) { c->lpVtbl->Close(c); R(c); }
}
static HRESULT load_pdf(UINT *pages) {
    static HMODULE shcore,pdf;
    if (!shcore) shcore=library(L"shcore.dll");
    if (!pdf) pdf=library(L"Windows.Data.Pdf.dll");
    LOAD(shcore,CreateRandomAccessStreamOverStream,IStream *,int,REFIID,void **);
    LOAD(com,WindowsCreateString,PCWSTR,UINT32,HSTRING *);
    LOAD(com,WindowsDeleteString,HSTRING);
    LOAD(com,RoGetActivationFactory,HSTRING,REFIID,void **);
    LOAD(pdf,PdfCreateRenderer,IDXGIDevice *,IPdfRendererNative **);
    HRESULT hr;
    IDXGIDevice *dx=NULL;
    HSTRING name=NULL;
    Statics *st=NULL;
    Load *op=NULL;
    IAsyncInfo *info=NULL;
    AsyncStatus status;
    const wchar_t type[]=L"Windows.Data.Pdf.PdfDocument";
    TRY(CreateRandomAccessStreamOverStream(stream,BSOS_DEFAULT,&clsStream,(void **)&ras));
    TRY(WindowsCreateString(type,_countof(type)-1,&name));
    TRY(RoGetActivationFactory(name,&clsStatics,(void **)&st));
    TRY(C(st,LoadFromStreamAsync,ras,&op));
    TRY(Q(op,&clsAsync,&info));
    for (;;) {
        TRY(C(info,get_Status,&status));
        if (status!=Started) break;
        Sleep(1);
    }
    if (status!=Completed) {
        HRESULT error=E_FAIL;
        C(info,get_ErrorCode,&error);
        hr=FAILED(error)?error:E_FAIL;
        goto done;
    }
    TRY(C(op,GetResults,&doc));
    TRY(C(doc,get_PageCount,pages));
    if (!*pages) { hr=E_FAIL; goto done; }
    if (!renderer) {
        TRY(Q(device,&dxDevice,&dx));
        TRY(PdfCreateRenderer(dx,&renderer));
    }
done:
    WindowsDeleteString(name);
    R(dx); R(info); R(op); R(st);
    return hr;
}

/* The SDK declares these newer D2D interfaces only for C++. Slots include
 * IUnknown and ID2D1Resource. Keep all ABI calls here. */
#define FN(o,n,type,...) ((type (STDMETHODCALLTYPE *)(void *,__VA_ARGS__))(*(void ***)(o))[n])
static HRESULT graphics(void) {
    if (dc) return S_OK;
    HMODULE d3d=library(L"d3d11.dll"),d2d=library(L"d2d1.dll");
    LOAD(d3d,D3D11CreateDevice,IDXGIAdapter *,D3D_DRIVER_TYPE,HMODULE,UINT,const D3D_FEATURE_LEVEL *,
         UINT,UINT,ID3D11Device **,D3D_FEATURE_LEVEL *,ID3D11DeviceContext **);
    LOAD(d2d,D2D1CreateDeviceContext,IDXGISurface *,const void *,ID2D1DeviceContext **);
    HRESULT hr;
    IDXGISurface *surface=NULL;
    D3D11_TEXTURE2D_DESC desc={FRAME_W,FRAME_H,1,1,DXGI_FORMAT_B8G8R8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,
                             D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,0,0};
    TRY(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,D3D11_CREATE_DEVICE_BGRA_SUPPORT,NULL,0,
                          D3D11_SDK_VERSION,&device,NULL,&ctx));
    TRY(C(device,CreateTexture2D,&desc,NULL,&target));
    desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    TRY(C(device,CreateTexture2D,&desc,NULL,&cpu));
    TRY(Q(target,&dxSurface,&surface));
    TRY(D2D1CreateDeviceContext(surface,NULL,&dc));
    FN(dc,51,void,float,float)(dc,96,96); /* SetDpi */
done:
    R(surface);
    if (FAILED(hr)) { R(cpu); R(target); R(ctx); R(device); }
    return hr;
}
static HRESULT load_svg(void) {
    HRESULT hr;
    IUnknown *root=NULL;
    float box[4]={0};
    struct { float value; int unit; } width={0},height={0};
    viewport=(D2D_SIZE_F){300,150};
    if (!dc5) TRY(Q(dc,&context5,&dc5));
    TRY(FN(dc5,115,HRESULT,IStream *,D2D_SIZE_F,IUnknown **)(dc5,stream,viewport,&svg));
    FN(svg,7,void,IUnknown **)(svg,&root); /* GetRoot */
    if (!root) return E_FAIL;
    /* ID2D1SvgElement::GetAttributeValue, POD overload */
    #define ATTR(name,type,p) FN(root,31,HRESULT,PCWSTR,int,void *,UINT)(root,name,type,&p,sizeof p)
    ATTR(L"viewBox",12,box);
    ATTR(L"width",13,width);
    ATTR(L"height",13,height);
    #undef ATTR
    if (width.value>0 && height.value>0 && !width.unit && !height.unit)
        viewport=(D2D_SIZE_F){width.value,height.value};
    else if (box[2]>0 && box[3]>0) viewport=(D2D_SIZE_F){box[2],box[3]};
    TRY(FN(svg,4,HRESULT,D2D_SIZE_F)(svg,viewport)); /* SetViewportSize */
done:
    R(root);
    return hr;
}
static void convert(DWORD *dst,const BYTE *src,int pitch,int w,int h,bool alpha) {
    for (int y=0;y<h;y++,src+=pitch) {
        const BYTE *p=src;
        for (int x=0;x<w;x++,p+=4) {
            unsigned r=p[2],g=p[1],b=p[0],a=alpha?p[3]:255;
            if (a && a<255) {
                r=(255*r+a/2)/a; g=(255*g+a/2)/a; b=(255*b+a/2)/a;
            }
            *dst++=r|(g<<8)|(b<<16)|(a<<24);
        }
    }
}
static float clamp(float x,float upper) { return fminf(upper,fmaxf(0,x)); }
static HRESULT draw_page(preview_reply *r) {
    HRESULT hr=S_OK;
    Page *page=NULL;
    preview_control c=request.control;
    float w=viewport.width,h=viewport.height;
    if (doc) {
        struct __x_ABI_CWindows_CFoundation_CSize size;
        TRY(C(doc,GetPage,r->page-1,&page));
        TRY(C(page,get_Size,&size));
        w=size.Width; h=size.Height;
    }
    if (!(w>0 && h>0 && w<1e7f && h<1e7f)) { hr=E_FAIL; goto done; }
    r->src_w=(int)ceilf(w); r->src_h=(int)ceilf(h);
    float scale=fminf(c.w/w,c.h/h)*(c.zoom?c.zoom:1);
    float sw=fminf(w,c.w/scale),sh=fminf(h,c.h/scale);
    float x=clamp((w-sw)/2-c.x/scale,w-sw),y=clamp((h-sh)/2-c.y/scale,h-sh);
    r->w=(int)fmaxf(1,roundf(sw*scale)); r->h=(int)fmaxf(1,roundf(sh*scale));
    D2D_COLOR_F bg=doc?(D2D_COLOR_F){1,1,1,1}:(D2D_COLOR_F){0};
    ((void(STDMETHODCALLTYPE *)(void *))(*(void ***)dc)[48])(dc); /* BeginDraw */
    FN(dc,47,void,D2D_COLOR_F *)(dc,&bg);
    if (doc) {
        PDF_RENDER_PARAMS prm={{x,y,x+sw,y+sh},(UINT)r->w,(UINT)r->h,{1,1,1,1},TRUE};
        hr=C(renderer,RenderPageToDeviceContext,(IUnknown *)page,dc,&prm);
    } else {
        float matrix[]={scale,0,0,scale,-x*scale,-y*scale},identity[]={1,0,0,1,0,0};
        FN(dc,30,void,float *)(dc,matrix); /* SetTransform */
        FN(dc5,116,void,IUnknown *)(dc5,svg);
        FN(dc,30,void,float *)(dc,identity);
    }
    HRESULT end=FN(dc,49,HRESULT,void *,void *)(dc,NULL,NULL);
    if (SUCCEEDED(hr)) hr=end;
    if (FAILED(hr)) goto done;
    D3D11_BOX area={0,0,0,(UINT)r->w,(UINT)r->h,1};
    C(ctx,CopySubresourceRegion,(ID3D11Resource *)cpu,0,0,0,0,(ID3D11Resource *)target,0,&area);
    D3D11_MAPPED_SUBRESOURCE map;
    TRY(C(ctx,Map,(ID3D11Resource *)cpu,0,D3D11_MAP_READ,0,&map));
    convert(shared->pixels[r->slot],map.pData,map.RowPitch,r->w,r->h,svg!=NULL);
    C(ctx,Unmap,(ID3D11Resource *)cpu,0);
done:
    close_obj(page); R(page);
    return hr;
}

static const GUID notify_id={0xfee7c112,0xe776,0x42b5,{0x9b,0xbf,0x00,0x48,0x52,0x4e,0x2b,0xd5}};
static const GUID engine_id={0x83015ead,0xb1e6,0x40d0,{0xa9,0x8a,0x37,0x14,0x5f,0xfe,0x1a,0xd1}};
static const GUID factory_id={0x4d645ace,0x26aa,0x4688,{0x9b,0xe1,0xdf,0x35,0x16,0x99,0x0b,0x93}};
static const GUID factory_class={0xb44392da,0x499b,0x446b,{0xa4,0xcb,0,0x5f,0xea,0xd0,0xe6,0xd5}};
static const GUID callback_key={0xc60381b8,0x83a4,0x41f8,{0xa3,0xd0,0xde,0x05,0x07,0x68,0x49,0xa9}};
static const GUID format_key={0x5066893c,0x8cf9,0x42bc,{0x8b,0x8a,0x47,0x22,0x12,0xe5,0x27,0x26}};
typedef struct {
    IMFMediaEngineNotify iface;
    volatile LONG refs,error,ready,refresh;
} listener;
static listener *events;
static IMFMediaEngineEx *engine;
static IWICImagingFactory *wic;
static IWICBitmap *bitmap;
static uint32_t seek;
static bool playing,started;
static ULONGLONG seeking;
#define M(m) engine->lpVtbl->m(engine)

static ULONG STDMETHODCALLTYPE retain(IMFMediaEngineNotify *p) {
    return InterlockedIncrement(&((listener *)p)->refs);
}
static ULONG STDMETHODCALLTYPE drop(IMFMediaEngineNotify *p) {
    ULONG n=InterlockedDecrement(&((listener *)p)->refs);
    if (!n) free(p);
    return n;
}
static HRESULT STDMETHODCALLTYPE query(IMFMediaEngineNotify *p,REFIID id,void **out) {
    if (!out) return E_POINTER;
    *out=NULL;
    if (!IsEqualIID(id,&IID_IUnknown) && !IsEqualIID(id,&notify_id)) return E_NOINTERFACE;
    *out=p; retain(p); return S_OK;
}
static HRESULT STDMETHODCALLTYPE notify(IMFMediaEngineNotify *p,DWORD event,DWORD_PTR a,DWORD b) {
    listener *l=(listener *)p;
    switch (event) {
    case MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE: SetEvent((HANDLE)a); return S_OK;
    case MF_MEDIA_ENGINE_EVENT_ERROR: InterlockedExchange(&l->error,b?(LONG)b:E_FAIL); break;
    case MF_MEDIA_ENGINE_EVENT_CANPLAY: InterlockedExchange(&l->ready,1); break;
    case MF_MEDIA_ENGINE_EVENT_SEEKED: case MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY:
        InterlockedExchange(&l->refresh,1); break;
    case MF_MEDIA_ENGINE_EVENT_ENDED: break;
    default: return S_OK;
    }
    SetEvent(wake);
    return S_OK;
}
static void audio_tags(void) {
    const PROPERTYKEY *keys[]={&PKEY_Title,&PKEY_Music_Artist,&PKEY_Music_AlbumTitle,&PKEY_Audio_EncodingBitrate,&PKEY_Audio_SampleRate};
    IPropertyStore *store=NULL;
    wchar_t path[FS_WPATH_MAX],value[256];
    preview_tags *t=&shared->tags;
    memset(t,0,sizeof *t);
    if (!fs_u8_to_w_long(request.path,path,FS_WPATH_MAX) ||
        FAILED(SHGetPropertyStoreFromParsingName(path,NULL,GPS_BESTEFFORT,&IID_IPropertyStore,(void **)&store))) return;
    for (int i=0;i<5;i++) {
        PROPVARIANT v={0};
        if (SUCCEEDED(C(store,GetValue,keys[i],&v))) {
            if (i>=3) PropVariantToUInt32(&v,i==3?&t->bitrate:&t->rate);
            else if (SUCCEEDED(PropVariantToString(&v,value,_countof(value))))
                fs_w_to_u8(value,i==0?t->title:i==1?t->artist:t->album,256);
        }
        PropVariantClear(&v);
    }
    R(store);
}
static void stop_engine(void) {
    if (engine) { M(Shutdown); R(engine); }
    R(bitmap);
    if (events) { drop(&events->iface); events=NULL; }
    playing=false; seek=0; seeking=0;
}
static HRESULT media_start(bool silent) {
    if (!mf) mf=library(L"mfplat.dll");
    LOAD(mf,MFStartup,ULONG,DWORD);
    LOAD(mf,MFCreateAttributes,IMFAttributes **,UINT32);
    LOAD(mf,MFCreateMFByteStreamOnStream,IStream *,IMFByteStream **);
    static IMFMediaEngineNotifyVtbl methods={query,retain,drop,notify};
    IMFMediaEngineClassFactory *factory=NULL;
    IMFMediaEngine *base=NULL;
    IMFAttributes *attr=NULL;
    IMFByteStream *bytes=NULL;
    wchar_t name[48];
    BSTR url=NULL;
    HRESULT hr;
    if (!started) { TRY(MFStartup(MF_VERSION,MFSTARTUP_FULL)); started=true; }
    events=calloc(1,sizeof *events);
    if (!events) return E_OUTOFMEMORY;
    events->iface.lpVtbl=&methods; events->refs=1;
    TRY(MFCreateAttributes(&attr,2));
    TRY(C(attr,SetUnknown,&callback_key,(IUnknown *)events));
    TRY(C(attr,SetUINT32,&format_key,DXGI_FORMAT_B8G8R8A8_UNORM));
    TRY(CoCreateInstance(&factory_class,NULL,CLSCTX_INPROC_SERVER,&factory_id,(void **)&factory));
    TRY(C(factory,CreateInstance,silent?MF_MEDIA_ENGINE_FORCEMUTE:0,attr,&base));
    TRY(Q(base,&engine_id,&engine));
    TRY(MFCreateMFByteStreamOnStream(stream,&bytes));
    TRY(C(engine,SetMuted,silent || request.force_mute || request.control.muted));
    TRY(C(engine,SetVolume,request.control.volume));
    swprintf_s(name,_countof(name),L"preview.%hs",request.ext);
    url=SysAllocString(name);
    TRY(C(engine,SetSourceFromByteStream,bytes,url));
    if (request.kind==PV_AUDIO) audio_tags();
done:
    SysFreeString(url);
    R(bytes); R(base); R(factory); R(attr);
    return hr;
}
static HRESULT video_frame(preview_reply *r) {
    LONGLONG pts;
    HRESULT hr=C(engine,OnVideoStreamTick,&pts);
    if (hr!=S_OK) return hr;
    if (seeking && fabs(pts/1e7-request.control.position)>.25 && GetTickCount64()<seeking) return S_FALSE;
    DWORD w=0,h=0;
    IWICBitmapLock *lock=NULL;
    TRY(C(engine,GetNativeVideoSize,&w,&h));
    if (!w || !h || w>INT_MAX || h>INT_MAX) return E_FAIL;
    preview_control c=request.control;
    float scale=fminf(1,fminf((float)c.w/w,(float)c.h/h));
    int tw=(int)fmaxf(1,roundf(w*scale)),th=(int)fmaxf(1,roundf(h*scale));
    static const GUID iid={0xec5ec8a9,0xc395,0x4314,{0x9c,0x77,0x54,0xd7,0xa9,0x35,0xff,0x70}};
    if (!wic) TRY(CoCreateInstance(&CLSID_WICImagingFactory,NULL,CLSCTX_INPROC_SERVER,&iid,(void **)&wic));
    if (tw!=r->w || th!=r->h) R(bitmap);
    if (!bitmap) TRY(C(wic,CreateBitmap,tw,th,&GUID_WICPixelFormat32bppBGRA,WICBitmapCacheOnLoad,&bitmap));
    r->src_w=w; r->src_h=h; r->w=tw; r->h=th;
    MFVideoNormalizedRect src={0,0,1,1};
    RECT dst={0,0,tw,th};
    MFARGB color={0,0,0,255};
    TRY(C(engine,TransferVideoFrame,(IUnknown *)bitmap,&src,&dst,&color));
    TRY(C(bitmap,Lock,NULL,WICBitmapLockRead,&lock));
    UINT pitch,bytes;
    BYTE *data;
    TRY(C(lock,GetStride,&pitch));
    TRY(C(lock,GetDataPointer,&bytes,&data));
    r->slot=reserve();
    if (r->slot<0) hr=S_FALSE;
    else {
        convert(shared->pixels[r->slot],data,pitch,tw,th,false);
        seeking=0;
    }
done:
    R(lock);
    return hr;
}
static HRESULT playback(preview_reply *r,bool changed,DWORD *delay) {
    HRESULT hr=events->error;
    if (FAILED(hr)) return hr;
    preview_control c=request.control;
    bool video=request.kind==PV_VIDEO;
    if (changed && (uint32_t)shared->wanted==request.gen) {
        TRY(C(engine,SetMuted,r->silent || c.muted || request.force_mute));
        TRY(C(engine,SetVolume,c.volume));
        bool play=!c.paused && !c.hidden;
        if (play!=playing) { TRY(play?M(Play):M(Pause)); playing=play; }
    }
    if (!events->ready) return S_FALSE;
    if (video && !M(HasVideo)) return E_FAIL;
    if (seek!=c.seek) {
        seek=c.seek;
        TRY(C(engine,SetCurrentTime,c.position));
        if (video) seeking=GetTickCount64()+750;
    }
    if (c.hidden) return S_FALSE;
    double duration=M(GetDuration);
    if (!(duration>0 && duration<INT_MAX)) return E_FAIL;
    r->duration=(float)duration; r->position=(float)M(GetCurrentTime);
    r->ended=M(IsEnded)!=0;
    if (r->ended) playing=false;
    bool refresh=InterlockedExchange(&events->refresh,0)!=0;
    if (playing) *delay=video?10:200;
    if (video && !r->ended) {
        hr=video_frame(r);
        if (hr!=S_OK) {
            if (hr==S_FALSE && !playing && (!bitmap || GetTickCount64()<seeking)) *delay=12;
            if (hr==S_FALSE && bitmap && (changed || refresh)) hr=S_OK;
            return hr;
        }
    }
    return S_OK;
done:
    return hr;
}

static void forget_cache(void) {
    if (cached.page) InterlockedExchange(&shared->busy[cached.slot],0);
    cached.page=0;
}
static void close_item(void) {
    forget_cache();
    preview_cancel(stream);
    stop_engine();
    R(svg); R(doc); close_obj(ras); R(ras); R(stream);
}
static HRESULT open_item(preview_reply *r) {
    stream=preview_stream();
    if (!preview_read_open(stream,request.path,request.hwnd)) return E_FAIL;
    if (request.kind>=PV_VIDEO) return media_start(false);
    HRESULT hr=graphics();
    if (FAILED(hr)) return hr;
    return request.kind==PV_PDF?load_pdf(&r->pages):load_svg();
}
static HRESULT document(preview_reply *r) {
    r->page=request.control.page;
    if (r->page>r->pages) r->page=r->pages;
    if (cached.page && cached.page==r->page && crop.w==request.control.w && crop.h==request.control.h &&
        crop.zoom==request.control.zoom && crop.x==request.control.x && crop.y==request.control.y) {
        *r=cached;
        r->gen=request.gen; r->cached=true;
        cached.page=0;
        return S_OK;
    }
    forget_cache();
    r->cached=false;
    while ((r->slot=reserve())<0) {
        if ((uint32_t)shared->wanted!=request.gen) return S_FALSE;
        Sleep(1);
    }
    return draw_page(r);
}
static void prefetch(preview_reply r) {
    if (!doc || (uint32_t)shared->wanted!=r.gen || r.page>=r.pages || (r.slot=reserve())<0) return;
    crop=request.control;
    ++r.page;
    if (SUCCEEDED(draw_page(&r))) cached=r;
    else InterlockedExchange(&shared->busy[r.slot],0);
}
void decoder_run(preview_shared *section,HANDLE signal) {
    shared=section; wake=signal;
    com=library(L"combase.dll");
    HRESULT (WINAPI *init)(RO_INIT_TYPE)=(void *)GetProcAddress(com,"RoInitialize");
    if (!init || FAILED(init(RO_INIT_MULTITHREADED))) return;
    preview_reply r={0};
    DWORD delay=INFINITE;
    uint32_t item=0;
    for (;;) {
        WaitForSingleObject(wake,delay);
        delay=INFINITE;
        bool changed=decoder_command(&request);
        if (!changed && !engine) continue;
        if (request.kind==PV_INFO) {
            if (request.control.muted && engine && SUCCEEDED(C(engine,SetMuted,TRUE))) {
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                InterlockedExchange64(&shared->silenced,now.QuadPart);
            }
            close_item(); item=0;
            InterlockedExchange(&shared->released,request.gen);
            continue;
        }
        preview_control *c=&request.control;
        if (c->w<=0 || c->w>FRAME_W || c->h<=0 || c->h>FRAME_H || !c->page ||
            !(c->zoom>=0 && c->zoom<=4 && c->volume>=0 && c->volume<=1)) return;
        HRESULT hr=S_OK;
        if (item!=request.item) {
            close_item();
            item=request.item;
            r=(preview_reply){0};
            hr=open_item(&r);
        }
        r.gen=request.gen; r.slot=-1;
        if (SUCCEEDED(hr)) {
            if (engine) hr=playback(&r,changed,&delay);
            else if (doc || svg) hr=document(&r);
            else hr=E_FAIL;
        }
        if (hr==MF_E_NO_AUDIO_PLAYBACK_DEVICE && request.kind==PV_VIDEO && !r.silent) {
            stop_engine();
            r.silent=true;
            IStream_Seek(stream,(LARGE_INTEGER){0},STREAM_SEEK_SET,NULL);
            hr=media_start(true);
            if (SUCCEEDED(hr)) hr=playback(&r,true,&delay);
        }
        if (FAILED(hr)) {
            if (r.slot>=0) InterlockedExchange(&shared->busy[r.slot],0);
            r.slot=-1;
            r.error=hr==(HRESULT)0x80048040 || hr==(HRESULT)0x80070056?PV_LOCKED:
                    hr==MF_E_NO_AUDIO_PLAYBACK_DEVICE?PV_NO_AUDIO:request.kind>=PV_VIDEO?PV_UNSUPPORTED:PV_BROKEN;
            close_item(); delay=INFINITE;
        }
        if (hr!=S_FALSE) {
            decoder_reply(&r);
            prefetch(r);
        }
    }
}
