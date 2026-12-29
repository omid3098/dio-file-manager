#define COBJMACROS
#include "preview_core.h"
#include "views.h"
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d %s\n", __LINE__, #x); exit(1); } } while (0)
long views_fill(fs_list *l) { (void)l; return FS_FAILED; }

static char path[MAX_PATH], dest[MAX_PATH];
static IStream *fixture(const void *p, DWORD bytes) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    DWORD wrote;
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(WriteFile(h, p, bytes, &wrote, NULL) && wrote == bytes);
    CloseHandle(h);
    IStream *s = preview_stream();
    CHECK(s && preview_read_open(s, path, NULL));
    CHECK(MoveFileA(path, dest) && DeleteFileA(dest));
    return s;
}
static DWORD WINAPI concurrent_read(void *arg) {
    char b[2];
    for (int i=0; i<128; ++i)
        CHECK(preview_at(arg, 0, b, sizeof b) && !memcmp(b, "ab", 2));
    return 0;
}
static void streams(void) {
    static char large[PREVIEW_LIMIT + 10] = "abcdef";
    IStream *s = fixture(large, sizeof large), *c;
    char b[4];
    CHECK(preview_at(s, 0, b, 2) && !memcmp(b, "ab", 2));
    CHECK(IStream_Clone(s, &c) == S_OK);
    CHECK(preview_at(s, 4, b, 2) && !memcmp(b, "ef", 2));
    CHECK(IStream_Read(c,b,2,NULL) == S_OK && !memcmp(b, "cd", 2));
    HANDLE thread = CreateThread(NULL, 0, concurrent_read, c, 0, NULL);
    CHECK(thread);
    for (int i=0; i<128; ++i)
        CHECK(preview_at(s, 4, b, 2) && !memcmp(b, "ef", 2));
    CHECK(WaitForSingleObject(thread, 3000)==WAIT_OBJECT_0);
    CloseHandle(thread);
    CHECK(FAILED(IStream_Write(s,b,1,NULL)));
    preview_cancel(s);
    CHECK(FAILED(IStream_Read(c,b,1,NULL)));
    IStream_Release(c);
    IStream_Release(s);
}
static float unit(const char *p, int n) { (void)p; (void)n; return 1; }
static void sample(const char *p, DWORD bytes, const char *want) {
    IStream *s = fixture(p, bytes);
    preview_text t = {0};
    CHECK(preview_read_text(s, &t) == (want != NULL));
    if (want) {
        CHECK(!strcmp(t.text, want));
        CHECK(preview_wrap(&t, 4, unit));
        if (strchr(want, '\n')) {
            CHECK(t.count == 6 && t.lines == 2);
            CHECK(t.rows[0].rtl && t.rows[1].rtl && !t.rows[1].number);
            CHECK(!t.rows[3].rtl && t.rows[3].number == 2 && t.rows[5].end == (int)strlen(want));
            CHECK(t.rows[0].end == 8);
        }
    }
    free(t.rows); free(t.text); IStream_Release(s);
}
static void archive(bool wide, bool broken) {
    unsigned char b[300] = {0};
    const char name[] = "گزارش.txt";
    int n = sizeof name - 1, end = 46 + n;
    memcpy(b,"PK\1\2",4); b[9]=8; b[24]=17; b[28]=(BYTE)n;
    memcpy(b+46,name,n);
    int e = end;
    if (wide) {
        memset(b+24,255,4); b[30]=12; b[e]=1; b[e+2]=8; b[e+4]=17; b[e+8]=1;
        e += 12; end=e;
        memcpy(b+e,"PK\6\6",4); b[e+4]=44; b[e+24]=b[e+32]=1; b[e+40]=(BYTE)end;
        e+=56; memcpy(b+e,"PK\6\7",4); b[e+8]=(BYTE)end; b[e+16]=1; e+=20;
    }
    memcpy(b+e,"PK\5\6",4);
    b[e+8]=b[e+10]=1; b[e+12]=(BYTE)end;
    if (wide) memset(b+e+8,255,12);
    if (broken) b[29]=255;
    IStream *s=fixture(b,e+22);
    preview_zip z={0};
    CHECK(preview_read_zip(s,&z)==!broken);
    if (!broken) CHECK(z.count==1 && !strcmp(z.rows[0].name,name) && z.bytes==(wide ? 4294967313ULL : 17));
    preview_free_zip(&z); IStream_Release(s);
}
static void expanded_name(bool utf8) {
    enum { length = 1001, end = 46 + length };
    BYTE b[end+22] = {0};
    memcpy(b,"PK\1\2",4);
    b[9]=utf8 ? 8 : 0;
    b[28]=length & 255; b[29]=length >> 8;
    if (utf8) {
        memset(b+46,0xff,101);  /* replacement characters before combining accents */
        for (int i=101; i<length; i+=2) memcpy(b+46+i,"\xcc\x81",2);
    } else memset(b+46,0x82,length);  /* CP437 é */
    memcpy(b+end,"PK\5\6",4);
    b[end+8]=b[end+10]=1; b[end+12]=end & 255; b[end+13]=end >> 8;
    IStream *s=fixture(b,sizeof b);
    preview_zip z={0};
    CHECK(preview_read_zip(s,&z) && z.count==1);
    const char *name=z.rows[0].name;
    CHECK(strlen(name)==(utf8 ? 1023u : 1022u));
    CHECK(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name,-1,NULL,0)>0);
    preview_free_zip(&z); IStream_Release(s);
}
/* 0xffff is a valid classic count as well as a possible ZIP64 sentinel. */
static void classic_limit(void) {
    DWORD bytes=47*65535;
    BYTE *b=calloc(1,bytes+22);
    CHECK(b);
    for (DWORD i=0; i<bytes; i+=47) {
        memcpy(b+i,"PK\1\2",4);
        b[i+24]=b[i+28]=1; b[i+46]='x';
    }
    memcpy(b+bytes,"PK\5\6",4);
    memset(b+bytes+8,255,4);
    memcpy(b+bytes+12,&bytes,4);
    IStream *s=fixture(b,bytes+22);
    free(b);
    preview_zip z={0};
    CHECK(preview_read_zip(s,&z));
    CHECK(z.count==65535 && z.bytes==65535 && !strcmp(z.rows[ZIP_ROWS-1].name,"x"));
    preview_free_zip(&z);
    IStream_Release(s);
}

int main(void) {
    snprintf(path,sizeof path,DFM_TEST_WORK "\\preview-%lu",GetCurrentProcessId());
    snprintf(dest,sizeof dest,"%s.moved",path);
    streams();
    sample("",0,""); sample("\xef\xbb\xbfhi",5,"hi"); sample("\xff\xfeh\0i\0",6,"hi");
    sample("\xfe\xff\0h\0i",6,"hi"); sample("ab\0c",4,NULL); sample("\1\2xyz",5,NULL);
    sample("\1abcdefghi",10,"\1abcdefghi");
    const char *mixed="سلامسلامس\nintabcdefgh";
    sample(mixed,(DWORD)strlen(mixed),mixed);
    archive(false,false); archive(true,false); archive(true,true); classic_limit();
    expanded_name(false); expanded_name(true);
    return 0;
}
