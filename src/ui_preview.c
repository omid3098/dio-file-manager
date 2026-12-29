/* One window, one preview session. The UI owns textures. Workers publish an
 * immutable result or wait for the UI to request the next animation frame. */
#include "dfm_cui_internal.h"
#include <platform/cui_platform.h>
#include "ui.h"
#include "ui_motion.h"
#include "preview_load.h"
#include "preview_helper.h"
#include "imgdec.h"
#include "shortcut.h"
#include "foldersize.h"
#include "shell.h"
#include <math.h>
#include <stdlib.h>
#include <shlwapi.h>

#define DOT " \xc2\xb7 "
#define LRM "\xe2\x80\x8e"
#define SHEET "preview-lines"
#define CARD "preview-card"
#define LINE_H 26
enum command { NONE, BACK, NEXT, CLOSE, OPEN, STAR, COPY_PATH, TRASH, DELETE_FOREVER, RESTORE,
               LOCATION, COPY_TEXT, PAUSE, MUTE, RETRY, TOGGLE, PREV_PAGE, NEXT_PAGE, MINUS, FIT, PLUS };
typedef struct {
    char path[FS_PATH_MAX];
    uint64_t stamp, size;
    imgdec_job *job;
    cui_texture tex;
    imgdec_result info;
    int w,h;
    bool waiting;
} picture;
static struct {
    bool open, ready, paused, cached, reloading, held, panning, backdrop, measuring;
    int i, count, pending, target_w, target_h;
    unsigned step, repeats; /* one-based manual frame request, completed repeats */
    char path[FS_PATH_MAX], name[UI_NAME_BYTES], original[FS_PATH_MAX], target[FS_PATH_MAX];
    fs_entry entry;
    preview_kind kind;
    ui_motion motion;
    preview_load *data;
    shortcut_job *link;
    bool checked, exists;
    picture image, adjacent[2];
    ui_art poster;
    preview_control sent;
    preview_reply reply;
    preview_tags tags;
    uint32_t page,seek;
    bool source,omitted,svg_failed,muted,video_press;
    float position,volume;
    cui_rect retry,scrub,volume_bar,play,mute,toggle;
    float zoom, pan_x, pan_y, fit, wrap, press_x, press_y, start_x, start_y;
    double since, sharpen, due, decode_ms;
    LARGE_INTEGER start;
    cui_rect stage, content, restore, close, open_button, star, trash, location;
} P;

bool preview_open(void) { return P.open; }
static bool media(void) { return P.kind>=PV_VIDEO && !P.reply.error; }
static bool vector(void) { return P.kind==PV_SVG && !P.source; }
static bool text_view(void) { return P.kind==PV_TEXT || P.source; }
bool preview_image(void) { return P.kind==PV_IMAGE || vector(); }
static bool zoomable(void) { return preview_image() || (P.kind==PV_PDF && !P.reply.error); }

static void drop_picture(picture *p) {
    imgdec_release(p->job);
    if (p->tex) cui_image_destroy(A.ui,p->tex);
    memset(p,0,sizeof *p);
}
static void stop_measuring(void) {
    if (P.measuring) { fsz_view(NULL,false); sizes_forget(); P.measuring=false; }
}
static void release_files(void) {
    helper_release(true);
    stop_measuring();
    imgdec_release(P.image.job); P.image.job=NULL; P.image.waiting=false;
    for (int k=0;k<2;k++) drop_picture(&P.adjacent[k]);
    shortcut_release(P.link); P.link=NULL;
    if (P.data && !P.data->done) { preview_load_drop(P.data); P.data=NULL; }
}
static void unload(void) {
    helper_release(false);
    stop_measuring();
    drop_picture(&P.image);
    shortcut_release(P.link); P.link=NULL;
    preview_load_drop(P.data); P.data=NULL;
}
void preview_close(void) {
    if (!P.open) return;
    LONGLONG muted=helper_silence();
    helper_stop();
    if (muted && A.frame_log) fprintf(A.frame_log,"Q %lld\n",muted);
    release_files();
    unload();
    memset(&P,0,sizeof P);
    cui_focus_id(A.ui,A.view==VIEW_LIST && A.vis_n ? cui_make_id(A.ui,ui_list_id()) : 0);
    cui_request_redraw(A.ui);
}

static bool path_at(int i, char *out) {
    if (i<0 || i>=A.vis_n || (app_item(i)->flags & FS_INCOMING)) return false;
    if (A.loc!=LOC_TRASH) return app_path_of(i,out,FS_PATH_MAX) && *out;
    const char *id=fs_extra(A.list,app_item(i)->id_off);
    if (!*id || strlen(id)>=FS_PATH_MAX) return false;
    strcpy_s(out,FS_PATH_MAX,id);
    return true;
}
static int neighbor(int i,int delta) {
    for (;i>=0 && i<A.vis_n;i+=delta)
        if (!(app_item(i)->flags & FS_INCOMING)) return i;
    return -1;
}
static bool matches(picture *p,int i,const char *path) {
    return p->stamp==app_item(i)->mtime && p->size==app_item(i)->size && !strcmp(path,p->path);
}

static void picture_start(picture *p,int i,const char *path,int w,int h) {
    imgdec_release(p->job);
    strcpy_s(p->path,sizeof p->path,path);
    p->stamp=app_item(i)->mtime; p->size=app_item(i)->size;
    p->w=w; p->h=h;
    p->job=imgdec_preview(path,w,h,A.hwnd);
    p->waiting=true;
}
static bool picture_poll(picture *p) {
    if (!p->waiting) return true;
    imgdec_result r;
    int state=imgdec_poll(p->job,&r);
    if (!state) return true;
    p->waiting=false;
    if (state>0) {
        if (p->tex && r.w==p->info.w && r.h==p->info.h)
            cui_image_update(A.ui,p->tex,0,0,r.w,r.h,r.rgba,r.w*4);
        else {
            if (p->tex) cui_image_destroy(A.ui,p->tex);
            p->tex=cui_image_create(A.ui,r.w,r.h,r.rgba);
        }
        r.rgba=NULL;
        p->info=r;
    }
    if (state<0 || r.frames<=1) { imgdec_release(p->job); p->job=NULL; }
    return p->tex!=0;
}
static void prefetch(int w,int h) {
    for (int k=0;k<2;k++) {
        int d=k?1:-1, i=neighbor(P.i+d,d);
        picture *p=&P.adjacent[k];
        char path[FS_PATH_MAX];
        if (!path_at(i,path) || preview_type(app_item(i),app_item_name(i))!=PV_IMAGE) { drop_picture(p); continue; }
        if (!matches(p,i,path)) {
            drop_picture(p);
            picture_start(p,i,path,w,h);
        }
        picture_poll(p);
    }
}

static void activate(int i,bool select,bool refresh) {
    char path[FS_PATH_MAX];
    if (!path_at(i,path)) { preview_close(); return; }
    picture keep={0};
    for (int k=0;k<2;k++) {
        if (!refresh && matches(&P.adjacent[k],i,path)) {
            keep=P.adjacent[k]; P.adjacent[k]=(picture){0};
        }
        drop_picture(&P.adjacent[k]);
    }
    /* A step can reuse the previous full-size texture as the opposite
     * neighbor. Never keep a live animated decoder for a past item. */
    int prev=P.i;
    picture old={0};
    if (!refresh && abs(i-prev)==1 && P.kind==PV_IMAGE && P.image.tex && P.image.info.frames==1 && !P.image.job) {
        old=P.image; P.image=(picture){0};
    }
    unload();
    P.adjacent[prev>i]=old;
    P.image=keep;
    P.cached=keep.tex!=0;
    P.i=i; P.count=A.vis_n; P.entry=*app_item(i);
    strcpy_s(P.path,sizeof P.path,path);
    snprintf(P.name,sizeof P.name,"%s",app_item_name(i));
    app_path_of(i,P.original,sizeof P.original);
    P.kind=preview_type(&P.entry,P.name);
    if (!refresh || !P.page) P.page=1;
    P.sent=(preview_control){0}; P.reply=(preview_reply){0}; P.tags=(preview_tags){0};
    P.source=P.omitted=P.svg_failed=P.video_press=false; P.position=0; P.seek=0;
    P.retry=P.scrub=P.volume_bar=P.play=P.mute=P.toggle=(cui_rect){0};
    P.ready=P.paused=P.checked=P.exists=P.held=P.reloading=false;
    P.backdrop=P.panning=false;
    P.location=P.restore=P.open_button=(cui_rect){0};
    P.pending=NONE; P.wrap=0; P.due=P.sharpen=0; P.decode_ms=0;
    P.step=P.repeats=0;
    P.target[0]=0; P.poster=(ui_art){0}; P.content=(cui_rect){0};
    P.since=cui_time(A.ui); QueryPerformanceCounter(&P.start);
    if (select) { app_select_only(i); A.reveal1=i+1; }
    if (!refresh) {
        P.pan_x=P.pan_y=P.zoom=0;
        ui_scroll_jump(SHEET,0); ui_scroll_jump(CARD,0);
    }
    if (P.kind==PV_IMAGE || P.kind>=PV_PDF) {
        ui_warm_thumb(path,P.entry.mtime,&P.poster);
        if (P.kind==PV_SVG) P.data=preview_load_start(PV_TEXT,path,A.hwnd);
    }
    else if (P.kind==PV_LINK) P.link=shortcut_read_start(path);
    else {
        if (P.kind==PV_FOLDER && !(P.entry.flags & FS_LINK)) P.measuring=sizes_preview_folder(path);
        P.data=preview_load_start(P.kind,path,A.hwnd);
        if (!P.data) P.kind=PV_INFO;
    }
    cui_request_redraw(A.ui);
}

void preview_show(void) {
    if (A.loc==LOC_OTHER || A.loc==LOC_FRESH || app_list_state()!=FS_DONE || !A.vis_n) return;
    int i=A.cursor;
    if (i<0 || i>=A.vis_n || (A.sel_n && !A.sel[i])) {
        i=0;
        while (i<A.vis_n && (!A.sel[i] || (app_item(i)->flags & FS_INCOMING))) ++i;
    }
    char path[FS_PATH_MAX];
    if (!path_at(i,path)) return;
    cmp_close(); ui_popups_close_all(A.ui); act_dismiss_popups(); ui_band_cancel();
    ui_menu_eat_activation();
    cui_focus_id(A.ui,0);
    P.open=true;
    P.volume=1;
    activate(i,false,false);
}

void preview_rebind(void) {
    if (!P.open) return;
    /* A quiet reload leaves the old, completed listing visible until the swap. */
    if (P.held && app_reload_pending()) return;
    if (app_list_state()==FS_LOADING) { P.reloading=true; return; }
    char path[FS_PATH_MAX];
    int i=P.i;
    if (!path_at(i,path) || strcmp(path,P.path)) {
        for (i=0;i<A.vis_n;i++) if (path_at(i,path) && !strcmp(P.path,path)) break;
        if (i==A.vis_n) {
            if (fsearch_running()) { P.reloading=true; return; }
            int next=neighbor(P.i,1);
            if (next<0) next=neighbor(A.vis_n-1,-1);
            if (next<0) { app_clear_selection(); preview_close(); }
            else activate(next,true,false);
            return;
        }
    }
    P.count=A.vis_n; P.i=i;
    if (!A.sel_n && (P.reloading || A.cursor<0)) { app_select_only(i); A.reveal1=i+1; }
    P.reloading=false;
    const fs_entry *e=app_item(i);
    if (P.entry.mtime!=e->mtime || P.entry.size!=e->size ||
        (P.held && !act_jobs_active() && !views_state() && !act_modal_open())) activate(i,false,true);
}

static void zoom_to(float zoom,float x,float y) {
    float z=!zoom?0:P.kind==PV_IMAGE?fminf(8,fmaxf(0.1f,zoom)):fminf(4,fmaxf(.5f,zoom));
    float r=z/fmaxf(0.00001f,P.zoom?P.zoom:P.fit);
    P.pan_x=z?P.pan_x*r+(1-r)*x:0;
    P.pan_y=z?P.pan_y*r+(1-r)*y:0;
    P.zoom=z;
}
static void seek_to(float position) {
    P.position=fminf(P.reply.duration,fmaxf(0,position));
    P.reply.ended=false;
    ++P.seek;
}
static void volume(float value) {
    P.volume=fminf(1,fmaxf(0,value));
    P.muted=P.volume==0;
}
static void turn_page(int delta,bool scroll) {
    if (!P.reply.pages) return;
    if (scroll && P.zoom>1 && P.content.h>P.stage.h) {
        float bound=(P.content.h-P.stage.h)/2;
        if (P.pan_y*delta>-bound+.5f) { P.pan_y-=delta*72; return; }
    }
    int page=(int)P.page+delta;
    if (page<1 || page>(int)P.reply.pages) return;
    P.page=page; P.pan_x=P.pan_y=0;
    if (scroll && P.zoom>1) P.pan_y=delta*P.stage.h*(P.zoom-1)/2;
}
static void command(int cmd) {
    if (cmd==CLOSE) { preview_close(); return; }
    if (P.reloading || P.held || P.i>=A.vis_n) return;
    bool bin=A.loc==LOC_TRASH;
    if (cmd==BACK || cmd==NEXT) {
        int d=cmd==BACK?-1:1, i=neighbor(P.i+d,d);
        if (i>=0) activate(i,true,false);
    } else if (cmd==OPEN && !bin) {
        int i=P.i; preview_close(); app_open_vis(i);
    } else if (cmd==STAR && !bin) {
        int i=P.i;
        if (A.loc==LOC_STARRED) { app_select_only(i); release_files(); P.held=true; }
        app_star_toggle_row(i);
    } else if (cmd==COPY_PATH && !bin) {
        if (SUCCEEDED(shell_copy_path(A.hwnd,P.path))) cui_toast(A.ui,"Path copied",.duration=2);
    } else if ((cmd==TRASH || cmd==DELETE_FOREVER || (bin && cmd==RESTORE)) && A.loc!=LOC_RECENT) {
        app_guard_delete_repeats(A.ui);
        app_select_only(P.i);
        release_files(); P.held=true;
        if (cmd==RESTORE) views_restore_selection();
        else act_preview_delete(cmd==DELETE_FOREVER);
    } else if (cmd==LOCATION && !bin && P.exists) {
        char folder[FS_PATH_MAX],leaf[FS_PATH_MAX];
        shortcut_place(P.target,folder,sizeof folder,leaf,sizeof leaf);
        preview_close(); act_navigate_reveal(folder,leaf);
    } else if (cmd==COPY_TEXT && text_view() && P.ready && P.data && P.data->done && P.data->text.text) {
        cui_set_clipboard_text(A.ui,P.data->text.text);
        cui_toast(A.ui,"Copied",.duration=2);
    } else if (cmd==RETRY) {
        activate(P.i,false,true);
    } else if (cmd==TOGGLE && P.kind==PV_SVG && !P.svg_failed) {
        P.source=!P.source;
        P.ready=false;
        P.since=cui_time(A.ui); QueryPerformanceCounter(&P.start);
        if (P.source) { helper_release(false); P.sent=(preview_control){0}; }
    } else if (cmd==PREV_PAGE || cmd==NEXT_PAGE) {
        turn_page(cmd==NEXT_PAGE?1:-1,false);
    } else if (cmd==MUTE && media() && !P.reply.silent) {
        P.muted=!P.muted;
        if (!P.muted && !P.volume) P.volume=1;
    } else if (cmd==PAUSE && media()) {
        if (P.reply.ended) seek_to(0);
        P.paused=!P.paused;
    } else if (cmd==PAUSE && P.image.info.frames>1) {
        P.paused=!P.paused; P.due=0; P.step=0;
    } else if (cmd>=MINUS && zoomable()) {
        zoom_to(cmd==FIT?0:(P.zoom?P.zoom:P.fit)*(cmd==MINUS?0.8f:1.25f),0,0);
    }
    cui_request_redraw(A.ui);
}

static DFM_NOINLINE bool inside(cui_rect r,float x,float y) {
    return x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h;
}
static bool backdrop(float x,float y) {
    if (inside(P.content,x,y) || y<HEADER_H || y>P.stage.y+P.stage.h+8) return false;
    if (cui_viewport_size(A.ui).x<NARROW_BELOW || P.count<=1) return true;
    return fabsf(y-P.stage.y-P.stage.h/2)>24 || (x>=52 && x<cui_viewport_size(A.ui).x-52);
}
static void pointer(float wheel) {
    cui_ctx *ui=A.ui;
    bool image=zoomable() && P.image.tex;
    float x=ui->mx,y=ui->my,cx=P.stage.x+P.stage.w/2,cy=P.stage.y+P.stage.h/2;
    if (image && wheel) zoom_to((P.zoom?P.zoom:P.fit)*(wheel>0?1.25f:0.8f),x-cx,y-cy);
    if (ui->mpressed[0] && !ui->hot_layer) {
        P.press_x=x; P.press_y=y; P.start_x=P.pan_x; P.start_y=P.pan_y;
        P.backdrop=backdrop(x,y);
        P.video_press=P.kind==PV_VIDEO && media() && inside(P.content,x,y);
        P.panning=image && inside(P.content,x,y) && inside(P.stage,x,y);
        if (P.panning && ui->click_count==2) {
            zoom_to(P.zoom?0:P.kind!=PV_IMAGE?1.5f:P.fit>=1?2:1,x-cx,y-cy);
            P.panning=false;
        }
    }
    float dx=x-P.press_x,dy=y-P.press_y;
    if (dx*dx+dy*dy>=16) P.backdrop=P.video_press=false;
    if (P.panning && P.zoom && ui->mdown[0]) {
        P.pan_x=P.start_x+dx; P.pan_y=P.start_y+dy;
        cui_set_cursor(ui,CUI_CURSOR_MOVE);
    }
    if (ui->mreleased[0]) {
        if (P.backdrop && backdrop(x,y) && !ui->release_outside) preview_close();
        if (P.video_press && inside(P.content,x,y)) command(PAUSE);
        P.backdrop=P.panning=P.video_press=false;
    }
}

static DFM_NOINLINE bool kpress(cui_key k) { return cui_shortcut(A.ui,0,k); }
static DFM_NOINLINE bool kctrl(cui_key k) { return cui_shortcut(A.ui,CUI_MOD_CTRL,k); }
#define KEY(k) kpress(CUI_KEY_##k)
#define CTRL(k) kctrl(CUI_KEY_##k)
void preview_keys(int delete_mods) {
    cui_ctx *ui=A.ui;
    float wheel=app_zoom_wheel();
    int cmd=P.pending; P.pending=NONE;
    if (KEY(ESCAPE) || (KEY(SPACE) && P.kind<PV_VIDEO)) { ui_menu_eat_activation(); preview_close(); return; }
    if (KEY(SPACE)) { ui_menu_eat_activation(); cmd=PAUSE; }
    else if (KEY(ENTER)) { ui_menu_eat_activation(); cmd=OPEN; }
    else if (KEY(LEFT)) cmd=BACK;
    else if (KEY(RIGHT)) cmd=NEXT;
    else if (KEY(S)) cmd=STAR;
    else if (cui_key_pressed(ui,CUI_KEY_DELETE) && !(delete_mods&CUI_MOD_CTRL)) cmd=delete_mods?DELETE_FOREVER:TRASH;
    else if (cui_shortcut(ui,CUI_MOD_CTRL|CUI_MOD_SHIFT,CUI_KEY_C)) cmd=COPY_PATH;
    else if (CTRL(C)) cmd=COPY_TEXT;
    else if (CTRL(Z)) act_undo();
    else if (!P.reloading && !P.held && (CTRL(HOME)||CTRL(END))) {
        int i=CTRL(HOME)?neighbor(0,1):neighbor(A.vis_n-1,-1);
        if (i>=0 && i!=P.i) activate(i,true,false);
    } else if (KEY(V) && P.kind==PV_SVG) cmd=TOGGLE;
    else if (media()) {
        if (KEY(K)) cmd=PAUSE;
        if (KEY(M)) cmd=MUTE;
        if (KEY(J) || cui_shortcut(ui,CUI_MOD_SHIFT,CUI_KEY_LEFT)) seek_to(P.position-5);
        if (KEY(L) || cui_shortcut(ui,CUI_MOD_SHIFT,CUI_KEY_RIGHT)) seek_to(P.position+5);
        if (KEY(HOME)) seek_to(0);
        bool over=inside(P.volume_bar,ui->mx,ui->my) || inside(P.mute,ui->mx,ui->my);
        if (KEY(UP) || (over && ui->scroll_dy>0)) volume(P.volume+.1f);
        if (KEY(DOWN) || (over && ui->scroll_dy<0)) volume(P.volume-.1f);
        ui->scroll_dy=0;
    } else if (zoomable()) {
        if (cui_key_pressed(ui,CUI_KEY_EQUAL)) cmd=PLUS;
        if (cui_key_pressed(ui,CUI_KEY_MINUS)) cmd=MINUS;
        if (KEY(0)) cmd=FIT;
        if (KEY(P) || KEY(K)) cmd=PAUSE;
        unsigned n=P.image.info.frames;
        if (P.paused && n>1 && (KEY(COMMA)||KEY(PERIOD)))
            P.step=1+(P.image.info.frame+(KEY(COMMA)?n-1:1))%n;
        if (P.kind==PV_PDF) {
            if (KEY(HOME) || KEY(END)) {
                P.page=KEY(END) && P.reply.pages?P.reply.pages:1;
                P.pan_x=P.pan_y=0;
            } else if (KEY(PAGE_UP) || KEY(PAGE_DOWN)) turn_page(KEY(PAGE_UP)?-1:1,false);
            else if (KEY(UP) || KEY(DOWN) || ui->scroll_dy) turn_page(KEY(UP) || ui->scroll_dy>0?-1:1,true);
        } else wheel+=ui->scroll_dy;
        ui->scroll_dy=0;
    } else {
        bool sheet=text_view() || P.kind==PV_ZIP;
        const char *id=sheet?SHEET:CARD;
        int line=text_view()?LINE_H*3:36;
        float page=P.content.h;
        if (sheet && (KEY(PAGE_UP) || KEY(PAGE_DOWN))) {
            float y,target,row=text_view()?LINE_H:36;
            ui_scroll_get(id,&y,&target,&page);
            page=fmaxf(row,floorf(page/row)*row);
        }
        float delta=KEY(UP)?-line:KEY(DOWN)?line:KEY(PAGE_UP)?-page:KEY(PAGE_DOWN)?page:
                    KEY(HOME)?-1e8f:KEY(END)?1e8f:0;
        if (delta) ui_scroll_by(id,0,delta);
    }
    if (cmd) command(cmd);
    else pointer(wheel);
}

/* File views also process raw presses (rubber band, DnD, right-click).
 * Isolate those inputs while retaining the normal layout and reveal path. */
void preview_background(bool begin) {
    cui_ctx *ui=A.ui;
    static float x,y,dx,dy;
    static bool press[3],down[3],up[3];
    if (begin) {
        x=ui->mx; y=ui->my; dx=ui->scroll_dx; dy=ui->scroll_dy;
        ui->mx=ui->my=-100; ui->scroll_dx=ui->scroll_dy=0;
        memcpy(press,ui->mpressed,sizeof press); memset(ui->mpressed,0,sizeof press);
        memcpy(down,ui->mdown,sizeof down); memset(ui->mdown,0,sizeof down);
        memcpy(up,ui->mreleased,sizeof up); memset(ui->mreleased,0,sizeof up);
        ui->text_in_len=0;
    } else {
        ui->mx=x; ui->my=y; ui->scroll_dx=dx; ui->scroll_dy=dy;
        memcpy(ui->mpressed,press,sizeof press); memcpy(ui->mdown,down,sizeof down); memcpy(ui->mreleased,up,sizeof up);
    }
}
static void finish(void) {
    if (P.ready) return;
    LARGE_INTEGER end,freq;
    QueryPerformanceCounter(&end); QueryPerformanceFrequency(&freq);
    P.decode_ms=(end.QuadPart-P.start.QuadPart)*1000.0/freq.QuadPart;
    P.ready=true;
}

/* The texture holds the visible frame. The worker can fill its one pixel
 * buffer immediately, then sleep until we present it or request a manual seek. */
static void animate(picture *p,double now) {
    imgdec_result *r=&p->info;
    if (!p->job || IsIconic(A.hwnd)) { P.due=0; return; }
    if (P.paused && !P.step) return;
    unsigned next=P.step?P.step-1:(r->frame+1)%r->frames;
    if (!P.due && !P.paused) P.due=now+r->delay_ms*.001;
    if (p->waiting && (P.step || now>=P.due)) {
        imgdec_result ready;
        int state=imgdec_poll(p->job,&ready);
        if (!state) return; /* Decoder completion wakes the UI. */
        if (state>0 && ready.frame!=next) {
            imgdec_frame(p->job,next);
            return;
        }
        picture_poll(p);
        if (!p->job || P.step) { P.step=0; P.paused=true; return; }
        if (!r->frame) ++P.repeats;
        if (r->frame==r->frames-1 && P.repeats>=r->repeats) {
            P.paused=true; P.repeats=0; P.due=0;
            return;
        }
        /* Carry ordinary lateness forward. After a stall, restart the clock
         * instead of issuing an unbounded burst of overdue frames. */
        double delay=r->delay_ms*.001;
        P.due+=delay;
        if (P.due<=now) P.due=now+delay;
        next=(r->frame+1)%r->frames;
    }
    if (!p->waiting) {
        imgdec_frame(p->job,next);
        p->waiting=true;
    }
    if (!P.paused) cui_request_wakeup(A.ui,(float)(P.due-now));
}

static void poll_image(int w,int h,double now) {
    picture *p=&P.image;
    if (!p->job && !p->tex) picture_start(p,P.i,P.path,w,h);
    if (p->info.frames<=1 && !picture_poll(p)) {
        P.kind=PV_INFO; P.data=preview_load_start(PV_INFO,P.path,A.hwnd);
        if (!P.data) finish();
        return;
    }
    if (!p->tex) {
        P.poster=(ui_art){0}; ui_warm_thumb(P.path,P.entry.mtime,&P.poster);
        return;
    }
    finish();
    imgdec_result *r=&p->info;
    if (r->frames>1) animate(p,now);
    else {
        if (P.zoom) {
            double factor=P.zoom*cui_dpi_scale(A.ui);
            w=(int)fmin(4096,ceil(factor*r->src_w));
            h=(int)fmin(4096,ceil(factor*r->src_h));
        }
        if (w!=P.target_w || h!=P.target_h) {
            P.target_w=w; P.target_h=h; P.sharpen=now+0.20;
        }
        if ((w>p->w || h>p->h) && (r->w<r->src_w || r->h<r->src_h)) {
            if (now>=P.sharpen) picture_start(p,P.i,P.path,w,h);
            else cui_request_wakeup(A.ui,(float)(P.sharpen-now));
        }
    }
}

static float advance(const char *s,int n);
static void decoder_error(preview_error error) {
    if (error==PV_CRASH) helper_stop();
    else helper_release(false);
    if (error==PV_BROKEN && P.kind==PV_SVG) {
        P.svg_failed=P.source=true;
        P.ready=false;
        cui_request_redraw(A.ui);
        return;
    }
    P.reply.error=error;
    finish();
}
void preview_minimize(bool hidden) {
    if (!media() || !P.sent.w || P.held || P.sent.hidden==hidden) return;
    P.sent.hidden=hidden;
    if (!helper_send(A.hwnd,P.kind,NULL,NULL,P.sent)) decoder_error(PV_CRASH);
}
static void poll_decoder(int w,int h,float dpi) {
    if (P.reply.error) return;
    if (!P.image.tex) {
        P.poster=(ui_art){0};
        ui_warm_thumb(P.path,P.entry.mtime,&P.poster);
    }
    float factor=fminf(1,fminf((float)FRAME_W/w,(P.kind==PV_VIDEO?1080.f:FRAME_H)/h));
    preview_control c={0};
    c.w=(int)fmaxf(1,roundf(w*factor)); c.h=(int)fmaxf(1,roundf(h*factor));
    c.page=P.page; c.zoom=P.zoom;
    c.x=P.pan_x*dpi*factor; c.y=P.pan_y*dpi*factor;
    c.volume=P.volume; c.muted=P.muted; c.paused=P.paused; c.hidden=media() && IsIconic(A.hwnd);
    c.seek=P.seek; c.position=c.seek==P.sent.seek?P.sent.position:P.position;
    if (memcmp(&c,&P.sent,sizeof c)) {
        if (!helper_send(A.hwnd,P.kind,P.sent.w?NULL:P.path,P.name,c)) { decoder_error(PV_CRASH); return; }
        P.sent=c;
    }
    for (;;) {
        preview_reply reply;
        const void *pixels;
        int state=helper_next(&reply,&pixels,P.kind==PV_AUDIO?&P.tags:NULL);
        if (state<0) decoder_error(PV_CRASH);
        if (state<=0) return;
        if (reply.error) { decoder_error(reply.error); return; }
        P.reply=reply;
        if (reply.page) P.page=reply.page;
        P.cached=reply.cached;
        P.position=reply.position;
        if (reply.ended) P.paused=true;
        picture *p=&P.image;
        if (pixels) {
            if (p->tex && (reply.w!=p->w || reply.h!=p->h)) {
                cui_image_destroy(A.ui,p->tex); p->tex=0;
            }
            p->w=reply.w; p->h=reply.h;
            if (p->tex) cui_image_update(A.ui,p->tex,0,0,p->w,p->h,pixels,p->w*4);
            else p->tex=cui_image_create(A.ui,p->w,p->h,pixels);
            helper_consumed(reply.slot);
            p->info.src_w=reply.src_w; p->info.src_h=reply.src_h;
            p->info.has_alpha=vector();
            ++p->info.frame;
        }
        if (P.kind==PV_AUDIO || p->tex) finish();
    }
}
static void poll(float width,float height) {
    if (P.reloading || P.held || P.i>=A.vis_n) return;
    double now=cui_time(A.ui);
    float dpi=cui_dpi_scale(A.ui);
    int w=(int)fminf(4096,ceilf(width*dpi)),h=(int)fminf(4096,ceilf(height*dpi));
    if (P.kind==PV_SVG && P.data && P.data->done && !P.checked) {
        P.checked=true;
        P.omitted=P.data->text.text && StrStrIA(P.data->text.text,"<text")!=NULL;
    }
    if (P.kind>=PV_PDF && !P.source) poll_decoder(w,h,dpi);
    else if (P.kind==PV_IMAGE) poll_image(w,h,now);
    else if (P.kind==PV_LINK) {
        if (P.link && shortcut_done(P.link)) {
            if (!P.checked) {
                strcpy_s(P.target,sizeof P.target,shortcut_target(P.link));
                shortcut_release(P.link);
                P.checked=true;
                P.link=P.target[0]?shortcut_check_start(P.target):NULL;
            } else {
                P.exists=shortcut_exists(P.link);
                shortcut_release(P.link); P.link=NULL;
            }
        }
        if (P.link) cui_request_wakeup(A.ui,0.03f);
        else finish();
    } else if (!P.data || P.data->done) {
        if (!P.source || !P.data || P.data->kind!=PV_TEXT) {
            P.kind=P.data?P.data->kind:PV_INFO;
            P.source=false;
        }
        if (text_view()) {
            float wrap=fminf(width,860)-(cui_viewport_size(A.ui).x>=440?56:16)-24;
            if (wrap!=P.wrap) {
                theme_mono(A.ui);
                if (!preview_wrap(&P.data->text,wrap,advance)) { P.source=false; P.kind=P.data->kind=PV_INFO; }
                P.wrap=wrap;
            }
        }
        finish();
    }
    if (P.ready) prefetch(w,h);
    else if (now<P.since+0.15) cui_request_wakeup(A.ui,(float)(P.since+0.15-now));
}

static DFM_NOINLINE cui_rect center(cui_rect r,float w,float h) {
    return (cui_rect){r.x+(r.w-w)/2,r.y+(r.h-h)/2,w,h};
}
static float clamp_pan(float x,float range) {
    float limit=fmaxf(0,range/2);
    return fmaxf(-limit,fminf(x,limit));
}
static void paint_image(cui_ctx *ui,cui_rect stage,void *arg) {
    (void)arg;
    picture *p=&P.image;
    cui_texture tex=p->tex?p->tex:P.poster.tex;
    if (!tex) return;
    float w=(float)(p->tex?p->info.src_w:P.poster.w),h=(float)(p->tex?p->info.src_h:P.poster.h);
    float fit=fminf(stage.w/w,stage.h/h);
    bool document=P.kind==PV_PDF || vector();
    P.fit=document?1:fit;
    float z=P.zoom?P.zoom*(document?fit:1):fit;
    cui_rect r=center(stage,w*z,h*z);
    r.x+=P.pan_x=clamp_pan(P.pan_x,r.w-stage.w);
    r.y+=P.pan_y=clamp_pan(P.pan_y,r.h-stage.h);
    P.content=r;
    if (document) r=center(stage,fminf(r.w,stage.w),fminf(r.h,stage.h));
    cui_corners rad=CUI_CORNERS(P.zoom?0:P.kind==PV_PDF?8:10);
    if (!P.zoom) cui_draw_shadow(ui,r,rad,18,0,(cui_vec2){0,8},CUI_RGBA(0x00000030));
    cui_push_clip(ui,stage);
    if (P.kind==PV_VIDEO) cui_draw_rect(ui,r,rad,CUI_RGB(0x0b0e14));
    if (p->info.has_alpha) {
        cui_color a=A.dark?CUI_RGB(0x2a2f35):CUI_RGB(0xdce1eb), b=A.dark?CUI_RGB(0x3b4148):CUI_RGB(0xeef1f7);
        cui_push_clip(ui,r);
        cui_draw_rect(ui,r,rad,a);
        /* Whole edge tiles keep the checker inside the same rounded frame as the image. */
        int cols=(int)fmaxf(1,roundf(r.w/12)), rows=(int)fmaxf(1,roundf(r.h/12));
        float dx=r.w/cols,dy=r.h/rows;
        int start=(int)fmaxf(0,floorf((stage.y-r.y)/dy)), left=(int)fmaxf(0,floorf((stage.x-r.x)/dx));
        for (int i=start;i<rows && r.y+dy*i<stage.y+stage.h;i++)
            for (int k=left+((i+left+1)&1);k<cols && r.x+dx*k<stage.x+stage.w;k+=2) {
                cui_corners edge={0};
                if (!i && k==cols-1) edge.tr=rad.tr;
                if (i==rows-1 && !k) edge.bl=rad.bl;
                if (i==rows-1 && k==cols-1) edge.br=rad.br;
                cui_draw_rect(ui,(cui_rect){r.x+dx*k,r.y+dy*i,dx,dy},edge,b);
            }
        cui_pop_clip(ui);
    }
    cui_draw_image(ui,tex,r,(cui_rect){0,0,1,1},rad,CUI_RGB(0xffffff));
    cui_draw_rect_border(ui,r,rad,(cui_color){0},cui_color_of(ui,A.dark && P.kind==PV_IMAGE?CUI_COLOR_BORDER:CUI_COLOR_BORDER_STRONG),1);
    cui_pop_clip(ui);
}

/* Keep punctuation beside the extension and preserve the order of path
 * components in a left-to-right cell with right-to-left basenames. */
#define DISPLAY_BYTES ((FS_PATH_MAX+4)*7)
static DFM_NOINLINE bool display_name(const char *s,cui_font font,float size,float width,char out[DISPLAY_BYTES]) {
    static char cut[FS_PATH_MAX+4];
    bool fitted=ui_measure_text_ltr(A.ui,font,size,s,-1).width>width;
    if (fitted) { ui_fit_name(s,width,size,cut); s=cut; }
    const char *dot=strrchr(s,'.');
    bool rtl=false;
    for (const char *p=s;*p;p++) {
        bool slash=*p=='/' || *p=='\\';
        if ((unsigned char)*p>=0xd6 && (unsigned char)*p<=0xdf) rtl=true;
        if (slash || (p==dot && rtl)) { memcpy(out,LRM,3); out+=3; }
        *out++=*p;
        if (slash) { memcpy(out,LRM,3); out+=3; rtl=false; }
    }
    *out=0;
    return fitted;
}
static char pv_shown[DISPLAY_BYTES];
static DFM_NOINLINE void name_text(cui_ctx *ui,cui_rect r,const char *s,cui_font font,float size) {
    display_name(s,font,size,r.w,pv_shown);
    cui_push_clip(ui,r);
    ui_draw_text_ltr(ui,font,size,(cui_vec2){r.x,r.y+(r.h-size*1.35f)/2},cui_color_of(ui,CUI_COLOR_FOREGROUND),pv_shown,-1);
    cui_pop_clip(ui);
}
static void paint_title(cui_ctx *ui,cui_rect r,void *arg) {
    (void)arg; name_text(ui,r,P.name,CUI_FONT_MEDIUM,14);
}
static void paint_zip(cui_ctx *ui,cui_rect r,void *arg) {
    zip_row *row=&P.data->zip.rows[*(int *)arg];
    ui_draw_text_ltr(ui,CUI_FONT_ICONS,16,(cui_vec2){r.x+16,r.y+8},
                     cui_color_of(ui,row->folder?CUI_COLOR_ACCENT:CUI_COLOR_TEXT_SECONDARY),
                     row->folder?CUI_ICON_FOLDER:CUI_ICON_FILE,-1);
    if (!row->folder) {
        char size[48]; fs_format_size(size,sizeof size,row->size);
        float w=ui_measure_text_ltr(ui,CUI_FONT_BODY,12,size,-1).width;
        ui_draw_text_ltr(ui,CUI_FONT_BODY,12,(cui_vec2){r.x+r.w-20-w,r.y+10},
                         cui_color_of(ui,CUI_COLOR_TEXT_SECONDARY),size,-1);
        r.w-=w+16;
    }
    r.x+=44; r.w-=64;
    name_text(ui,r,row->name,CUI_FONT_BODY,14);
}
static float advance(const char *s,int n) {
    static struct { unsigned key; float width; } widths[512];
    unsigned key=0; memcpy(&key,s,n);
    unsigned slot=(key^(key>>7)^(key>>16))&511;
    if (widths[slot].key!=key) {
        widths[slot].key=key;
        widths[slot].width=*s=='\t'?36:ui_measure_text_ltr(A.ui,CUI_FONT_MONO,15,s,n).width;
    }
    return widths[slot].width;
}
static DFM_NOINLINE void queue(int cmd) { P.pending=cmd; cui_request_redraw(A.ui); }
static DFM_NOINLINE void pv_text_ex(const char *s,cui_font font,float size,cui_color col,cui_size w,cui_text_align al,bool tab,cui_direction dir) {
    cui_text_opts o={.font=font,.size=size,.color=col,.width=w,.align=al,.nowrap=true,.tabular=tab,.direction=dir};
    cui_text_ex(A.ui,s,&o);
}
static DFM_NOINLINE void pill_text(const char *s,cui_color c) {
    pv_text_ex(s,0,12,c,CUI_FIT,0,true,CUI_DIRECTION_LTR);
}
static DFM_NOINLINE void pv_card_open(cui_dir dir,float w,float h,float pad_x,float gap,cui_align al) {
    P.content=center(P.stage,w,h);
    cui_box b={.dir=dir,.width=CUI_PX(w),.height=CUI_PX(h),.pad_x=pad_x,.gap=gap,.align=al,
               .radius=14,.border=1,.bg=CUI_COLOR_SURFACE_RAISED,.clip=true,.elevation=CUI_ELEVATION_RAISED};
    cui_box_begin(A.ui,&b);
}
#define pv_card(dir,w,h,px,gap,al) CUI__SCOPE(pv_card_open((dir),(w),(h),(px),(gap),(al)),cui_box_end(A.ui))
static DFM_NOINLINE void pv_scroll_open(void) {
    cui_scroll_opts b={.id=CARD,.width=CUI_FILL,.height=CUI_FILL};
    cui_scroll_begin(A.ui,&b);
}
#define pv_scroll() CUI__SCOPE(pv_scroll_open(),cui_scroll_end(A.ui))
static DFM_NOINLINE void pv_bar_open(float h,float px,float gap,cui_color bg) {
    cui_box b={.dir=CUI_ROW,.width=CUI_FILL,.height=CUI_PX(h),.pad_x=px,.gap=gap,.align=CUI_ALIGN_CENTER,.bg=bg};
    cui_box_begin(A.ui,&b);
}
#define pv_bar(h,px,gap,bg) CUI__SCOPE(pv_bar_open((h),(px),(gap),(bg)),cui_box_end(A.ui))
static DFM_NOINLINE void pv_col_bg_open(cui_color bg) {
    cui_box b={.dir=CUI_COLUMN,.width=CUI_FILL,.height=CUI_FILL,.bg=bg};
    cui_box_begin(A.ui,&b);
}
#define pv_col_bg(bg) CUI__SCOPE(pv_col_bg_open(bg),cui_box_end(A.ui))
static void sheet(float w,float h,bool gutter) {
    cui_ctx *ui=A.ui;
    bool zip=P.kind==PV_ZIP;
    preview_zip *z=&P.data->zip;
    preview_text *t=&P.data->text;
    int rows=zip?(int)(z->count>ZIP_ROWS?ZIP_ROWS:z->count):t->count;
    int header_h=zip?(w<480?56:44):t->truncated?44:0;
    if (zip) h=fminf(h,72+36.0f*rows+(!rows?80:0));
    pv_card(CUI_COLUMN,w,h,0,0,0) {
        char size[48],s[200];
        if (header_h) {
            fs_format_size(size,sizeof size,zip?z->bytes:P.entry.size);
            if (zip) snprintf(s,sizeof s,"%llu files, %llu folders" DOT "%s uncompressed%s",
                              z->count-z->folders,z->folders,size,z->count>ZIP_ROWS?DOT "showing first 500":"");
            else snprintf(s,sizeof s,"Showing first 256 KB of %s",size);
            pv_bar((float)header_h,16,8,CUI_COLOR_SURFACE_MUTED) {
                ui_txt_fill(ui,s,CUI_FONT_MEDIUM,zip && w>=480?14:12,CUI_COLOR_TEXT_SECONDARY,CUI_TEXT_LEFT,!zip);
                if (!zip && A.loc!=LOC_TRASH && ui_btn(ui,"Open",CUI_BUTTON_GHOST,CUI_SIZE_SM,false)) queue(OPEN);
            }
        }
        if (!rows) {
            ui_box_p(ui,CUI_COLUMN,CUI_FILL,CUI_FILL,0,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                ui_txt(ui,zip?"Archive is empty":"Empty file",CUI_FONT_BODY,14,CUI_COLOR_TEXT_SECONDARY,true);
            }
        } else {
            /* Split the unused fraction of a text line between both margins. */
            float available=h-header_h-24;
            float extra=!zip && available>=LINE_H?fmodf(available,LINE_H):0;
            cui_gap(ui,12+floorf(extra/2));
            int first,last;
            ui_vlist_begin(ui,SHEET,rows,zip?36:LINE_H,&first,&last);
            for (int i=first;i<last;i++) {
                if (zip) {
                    cui_push_id_int(ui,i);
                    cui_canvas_result r=cui_canvas(ui,"zip-file",CUI_FILL,CUI_PX(36),paint_zip,&i,sizeof i);
                    if (r.hovered) cui_tooltip(ui,z->rows[i].name);
                    cui_pop_id(ui);
                } else {
                    visual_row row=t->rows[i];
                    cui_box b={.dir=CUI_ROW,.width=CUI_FILL,.height=CUI_PX(LINE_H),.align=CUI_ALIGN_CENTER,.pad_right=20,.clip=true};
                    cui_box_begin(ui,&b);
                    if (gutter) {
                        if (row.number) snprintf(s,sizeof s,"%d",row.number); else *s=0;
                        pv_text_ex(s,0,12,CUI_COLOR_TEXT_MUTED,CUI_PX(40),CUI_TEXT_RIGHT,true,0);
                    }
                    cui_gap(ui,16);
                    char end=t->text[row.end]; t->text[row.end]=0;
                    pv_text_ex(t->text+row.start,CUI_FONT_MONO,15,(cui_color){0},CUI_FILL,
                               row.rtl?CUI_TEXT_RIGHT:CUI_TEXT_LEFT,false,row.rtl?CUI_DIRECTION_RTL:CUI_DIRECTION_LTR);
                    t->text[row.end]=end;
                    cui_box_end(ui);
                }
            }
            ui_vlist_end(ui);
            cui_gap(ui,12+ceilf(extra/2));
        }
    }
}
static void paint_poster(cui_ctx *ui,cui_rect r,void *arg) {
    ui_draw_art_fit(ui,arg,r.x+r.w/2,r.y+r.h/2,r.w,6,1,false);
}
static void paint_art(cui_ctx *ui,cui_rect r,void *arg) {
    ui_art *art=arg;
    float x=r.x+r.w/2,y=r.y+r.h/2;
    fs_visual vis=fs_visual_class(P.entry.flags);
    cui_color bg=cui_color_of(ui,CUI_COLOR_SURFACE_RAISED);
    if (P.kind==PV_FOLDER) ui_draw_folder(ui,x,y,r.w,bg,vis==VIS_HIDDEN?VIS_NORMAL:vis);
    else {
        if (art->tex) paint_poster(ui,r,arg);
        else ui_draw_file(ui,x,y,r.w,P.name,P.entry.kind,bg,P.entry.flags & FS_SYSTEM);
        if (vis>=VIS_SYSTEM_HIDDEN) ui_system_badge(ui,x,y,r.w,VIS_SYSTEM_VISIBLE);
    }
}
static DFM_NOINLINE void rule(bool vertical) {
    cui_box b={.width=vertical?CUI_PX(1):CUI_FILL,.height=vertical?CUI_PX(16):CUI_PX(1),
               .bg=vertical?CUI_COLOR_BORDER_STRONG:CUI_COLOR_BORDER_SUBTLE};
    cui_box_begin(A.ui,&b); cui_box_end(A.ui);
}
static DFM_NOINLINE void fit_label(const char *s,float width,int size,cui_color color) {
    bool fitted=display_name(s,CUI_FONT_MEDIUM,(float)size,width,pv_shown);
    pv_text_ex(pv_shown,CUI_FONT_MEDIUM,(float)size,color,CUI_FIT,0,false,CUI_DIRECTION_LTR);
    if (fitted) cui_tooltip(A.ui,s);
}
static void card(float width,float height) {
    cui_ctx *ui=A.ui;
    bool compact=height<250,folder=P.kind==PV_FOLDER,lnk=P.kind==PV_LINK,bin=A.loc==LOC_TRASH;
    ui_art art={0};
    if (!folder && !P.reloading && P.i<A.vis_n) {
        if (!ui_warm_thumb(P.path,P.entry.mtime,&art)) {
            ui_thumb cover;
            if (!lnk && ui_thumb_lookup(P.path,P.entry.mtime,128,&cover))
                art=(ui_art){cover.tex,cover.w,cover.h};
            else ui_preview_icon(P.i,&art);
        }
    }
    const char *keys[10],*values[10],*reason=NULL;
    char size[48],date[64],count[48],parent[FS_PATH_MAX];
    float w=fminf(width,440), pad=compact?16:24, icon=compact?28:64;
    int n=0;
#define META(key,value) do {keys[n]=key; values[n++]=value;} while(0)
    preview_load *data=P.data && P.data->done?P.data:NULL;
    fs_format_size(size,sizeof size,P.entry.size);
    fs_format_time(date,sizeof date,P.entry.mtime);
    if (folder) {
        uint64_t bytes;
        int status=fsz_get(P.path,&bytes);
        if (!data) META("Items","Counting\xe2\x80\xa6");
        else if (data->items>=0) {
            snprintf(count,sizeof count,data->items>1000?"1,000+ items":data->items==1?"%d item":"%d items",data->items);
            META("Items",count);
        }
        if (status==FSZ_DONE) { fs_format_size(size,sizeof size,bytes); META("Size",size); }
        else if (status==FSZ_PENDING) META("Size","Measuring\xe2\x80\xa6");
    } else if (lnk) {
        META("Target",P.link?"Checking\xe2\x80\xa6":P.exists?P.target:"Target not found");
    } else {
        static const char *labels[]={"Type","Author","Pages","Words","Product","Version"};
        if (data) reason=data->reason;
        META("Type",data && data->props[0][0]?data->props[0]:fs_kind_name(P.entry.kind));
        if (data) for (int i=1;i<6;i++) if (data->props[i][0]) META(labels[i],data->props[i]);
        META("Size",size);
    }
    META("Modified",date);
    if (bin) META("In Trash",P.original);
    else if (folder && fs_parent(P.path,parent,sizeof parent)) META("Location",parent);
#undef META
    float gap=compact?8:12, rh=compact?20:28;
    float total=(compact?112:234)+rh*(compact?(n+1)/2:n)+(reason?gap+22:0);
    float h=fminf(height,total);
    pv_card(CUI_COLUMN,w,h,0,0,0) {
        pv_scroll() {
            ui_box_p(ui,CUI_COLUMN,CUI_FILL,CUI_FIT,gap,pad,compact?12:24,CUI_ALIGN_CENTER,0) {
                ui_box_p(ui,compact?CUI_ROW:CUI_COLUMN,CUI_FILL,CUI_FIT,8,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                    cui_canvas(ui,"preview-art",CUI_PX(icon),CUI_PX(icon),paint_art,&art,sizeof art);
                    fit_label(P.name,w-pad*2-(compact?40:0),compact?16:18,CUI_COLOR_FOREGROUND);
                }
                if (reason) ui_txt(ui,reason,CUI_FONT_BODY,compact?12:14,CUI_COLOR_TEXT_SECONDARY,true);
                rule(false);
                ui_box_s(ui,CUI_COLUMN,CUI_FILL,CUI_FIT,0) {
                    int cols=compact?2:1;
                    float col=(w-2*pad-12*(cols-1))/cols;
                    for (int k=0;k<n;k+=cols) {
                        ui_box_s(ui,CUI_ROW,CUI_FILL,CUI_PX(rh),12) {
                            for (int j=k;j<n && j<k+cols;++j) {
                                float sz=compact?12:14;
                                float key_w=ui_measure_text_ltr(ui,CUI_FONT_BODY,sz,keys[j],-1).width;
                                ui_box_p(ui,CUI_ROW,CUI_PX(col),CUI_FILL,0,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_BETWEEN) {
                                    ui_txt(ui,keys[j],CUI_FONT_BODY,sz,CUI_COLOR_TEXT_MUTED,true);
                                    fit_label(values[j],col-key_w-8,(int)sz,CUI_COLOR_FOREGROUND);
                                }
                            }
                        }
                    }
                }
                ui_box_p(ui,CUI_ROW,CUI_FILL,CUI_FIT,8,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                    int sz=compact?CUI_SIZE_SM:CUI_SIZE_MD;
                    if (ui_btn_i(ui,bin?"Restore":folder?"Open Folder":lnk?"Open":"Open in Default App",
                                 bin?CUI_ICON_UNDO_2:folder?CUI_ICON_FOLDER_OPEN:CUI_ICON_EXTERNAL_LINK,NULL,NULL,
                                 CUI_BUTTON_PRIMARY,sz,CUI_FIT,false)) queue(bin?RESTORE:OPEN);
                    P.open_button=cui_last_rect(ui);
                    if (lnk && P.exists && !bin) {
                        if (ui_btn(ui,"Open File Location",CUI_BUTTON_SECONDARY,sz,false)) queue(LOCATION);
                        P.location=cui_last_rect(ui);
                    }
                }
            }
        }
    }
}

static DFM_NOINLINE cui_rect icon_button(int cmd,const char *icon,const char *tip,bool top,bool disabled,bool mini) {
    cui_ctx *ui=A.ui;
    cui_color color=CUI_COLOR_TEXT_SECONDARY;
    if (cmd==STAR && P.i<A.vis_n && app_is_starred(P.i)) color=CUI_COLOR_ACCENT;
    if (cmd==TRASH && inside(P.trash,ui->mx,ui->my)) color=CUI_COLOR_DANGER;
    if (cui_icon_button(ui,icon,.tooltip=tip,.size=mini?CUI_SIZE_SM:CUI_SIZE_MD,.disabled=disabled,.color=color)) queue(cmd);
    if (top) chrome_nodrag_last();
    return cui_last_rect(ui);
}
static DFM_NOINLINE void actions(bool wide) {
    bool bin=A.loc==LOC_TRASH;
    if (bin && wide) {
        if (ui_btn_i(A.ui,"Restore",CUI_ICON_UNDO_2,NULL,NULL,CUI_BUTTON_SECONDARY,CUI_SIZE_MD,CUI_FIT,false)) queue(RESTORE);
        P.restore=cui_last_rect(A.ui); chrome_nodrag_last();
    } else if (bin) P.restore=icon_button(RESTORE,CUI_ICON_UNDO_2,"Restore",false,false,false);
    else {
        icon_button(OPEN,P.kind==PV_FOLDER?CUI_ICON_FOLDER_OPEN:CUI_ICON_EXTERNAL_LINK,"Open (Enter)",wide,false,false);
        P.star=icon_button(STAR,CUI_ICON_STAR,P.i<A.vis_n && app_is_starred(P.i)?"Unstar (S)":"Star (S)",wide,false,false);
        icon_button(COPY_PATH,CUI_ICON_LINK,"Copy Path (Ctrl+Shift+C)",wide,false,false);
    }
    if (A.loc!=LOC_RECENT) P.trash=icon_button(TRASH,CUI_ICON_TRASH_2,bin?"Delete Permanently (Delete)":"Move to Trash (Delete)",wide,false,false);
}
static void header(float width,bool wide) {
    cui_ctx *ui=A.ui;
    char counter[48]; snprintf(counter,sizeof counter,"%d / %d",P.i+1,P.count);
    float cw=8*(float)strlen(counter);
    float tools=wide?(A.loc==LOC_RECENT?120:160):0;
    float budget=width-(16+36+84+32+28+tools+cw);
    float tw=ui_measure_text_ltr(ui,CUI_FONT_MEDIUM,14,P.name,-1).width;
    float title=fminf(fminf(520,tw+4),fmaxf(16,budget));
    chrome_begin_frame();
    pv_bar(HEADER_H,8,4,CUI_COLOR_SURFACE) {
        ui_motion_inline_begin(ui,&P.motion,1,UI_MOTION_MENU_S,UI_MOTION_PANEL_A0,0);
        P.close=icon_button(CLOSE,CUI_ICON_X,"Close Preview (Esc)",true,false,false);
        cui_canvas_result r=cui_canvas(ui,"preview-name",CUI_PX(title),CUI_PX(36),paint_title,NULL,0);
        chrome_nodrag_last();
        if (r.hovered && tw>title) cui_tooltip(ui,P.name);
        pv_text_ex(counter,CUI_FONT_MEDIUM,12,CUI_COLOR_TEXT_SECONDARY,CUI_FIT,0,true,CUI_DIRECTION_LTR);
        cui_spacer(ui);
        if (wide) actions(true);
        chrome_window_buttons();
    }
}

static DFM_NOINLINE void chevron(bool right,bool wide) {
    int d=right?1:-1;
    bool disabled=P.reloading || neighbor(P.i+d,d)<0;
    cui_ctx *ui=A.ui;
    float edge=wide?40:32;
    cui_box b={.width=CUI_PX(edge),.height=CUI_PX(edge),.radius=edge/2,.border=wide?1:0,
               .border_color=CUI_COLOR_BORDER_STRONG,.bg=wide?CUI_COLOR_SURFACE_RAISED:(cui_color){0},
               .align=CUI_ALIGN_CENTER,.justify=CUI_JUSTIFY_CENTER,.opacity=disabled?0.35f:1};
    cui_box_begin(ui,&b);
    if (P.count>1 || !wide)
        icon_button(right?NEXT:BACK,right?CUI_ICON_CHEVRON_RIGHT:CUI_ICON_CHEVRON_LEFT,
                    right?"Next Item (Right)":"Previous Item (Left)",false,disabled,!wide);
    cui_box_end(ui);
}
static void error_card(float width,float height) {
    cui_ctx *ui=A.ui;
    preview_error e=P.reply.error;
    bool compact=height<250,bin=A.loc==LOC_TRASH,crash=e==PV_CRASH;
    const char *title=crash?"Preview stopped unexpectedly":e==PV_LOCKED?"This PDF is password-protected":
                      e==PV_BROKEN?"Couldn't render this PDF":e==PV_NO_AUDIO?"No audio output device found":
                      "Playback isn't supported for this format";
    const char *body=crash?"Your files weren't affected.":e==PV_LOCKED?"Open it in your PDF viewer to unlock and read it.":
                     e==PV_BROKEN?"The file may be damaged or use an unsupported PDF feature.":NULL;
    const char *icon=crash?CUI_ICON_CIRCLE_ALERT:e==PV_LOCKED?CUI_ICON_LOCK:CUI_ICON_TRIANGLE_ALERT;
    float w=fminf(width,440),h=fminf(height,compact?(body?144:112):body?224:184);
    pv_card(CUI_COLUMN,w,h,0,0,0) {
        pv_scroll() {
            ui_box_p(ui,CUI_COLUMN,CUI_FILL,CUI_FIT,compact?8:12,compact?12:24,compact?14:24,CUI_ALIGN_CENTER,0) {
                ui_box_p(ui,compact?CUI_ROW:CUI_COLUMN,CUI_FILL,CUI_FIT,8,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                    if (e==PV_UNSUPPORTED && P.poster.tex) {
                        float px=compact?28:56;
                        cui_canvas(ui,"poster",CUI_PX(px),CUI_PX(px),paint_poster,&P.poster,sizeof P.poster);
                    } else cui_icon(ui,icon,compact?28:48,CUI_COLOR_TEXT_SECONDARY);
                    ui_txt_fill(ui,title,CUI_FONT_MEDIUM,compact?15:18,CUI_COLOR_FOREGROUND,CUI_TEXT_CENTER,false);
                }
                if (body) ui_txt_fill(ui,body,CUI_FONT_BODY,compact?12:14,CUI_COLOR_TEXT_SECONDARY,CUI_TEXT_CENTER,false);
                ui_box_p(ui,CUI_ROW,CUI_FILL,CUI_FIT,8,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                    int sz=compact?CUI_SIZE_SM:CUI_SIZE_MD;
                    if (crash) {
                        if (ui_btn_i(ui,"Retry",CUI_ICON_REFRESH_CW,NULL,NULL,CUI_BUTTON_PRIMARY,sz,CUI_FIT,false)) queue(RETRY);
                        P.retry=cui_last_rect(ui);
                    }
                    if (ui_btn_i(ui,bin?"Restore":"Open in Default App",bin?CUI_ICON_UNDO_2:CUI_ICON_EXTERNAL_LINK,NULL,NULL,
                                 crash?CUI_BUTTON_SECONDARY:CUI_BUTTON_PRIMARY,sz,CUI_FIT,false)) queue(bin?RESTORE:OPEN);
                    P.open_button=cui_last_rect(ui);
                }
            }
        }
    }
}
static void audio_card(float width,float height) {
    cui_ctx *ui=A.ui;
    bool compact=width<460 || height<160;
    float w=fminf(width,460),h=compact?104:160,px=compact?64:112;
    preview_tags *t=&P.tags;
    char title[UI_NAME_BYTES],by[528],tech[96];
    snprintf(title,sizeof title,"%s",P.name);
    char *dot=strrchr(title,'.');
    if (dot) *dot=0;
    const char *artist=_stricmp(t->artist,"Unknown Artist")?t->artist:"";
    snprintf(by,sizeof by,"%s%s%s",artist,*artist && *t->album?DOT:"",t->album);
    snprintf(tech,sizeof tech,"%.12s",fs_ext_of(P.name));
    _strupr_s(tech,sizeof tech);
    if (t->bitrate) snprintf(tech+strlen(tech),sizeof tech-strlen(tech),DOT "%lu kbps",t->bitrate/1000);
    if (t->rate) snprintf(tech+strlen(tech),sizeof tech-strlen(tech),DOT "%.4g kHz",t->rate/1000.);
    ui_thumb cover;
    if (!P.poster.tex && ui_thumb_lookup(P.path,P.entry.mtime,128,&cover))
        P.poster=(ui_art){cover.tex,cover.w,cover.h};
    pv_card(CUI_ROW,w,h,compact?12:24,compact?12:20,CUI_ALIGN_CENTER) {
        cui_box b={.width=CUI_PX(px),.height=CUI_PX(px),.radius=10,.clip=true,.bg=CUI_COLOR_ACCENT_SUBTLE,
                   .align=CUI_ALIGN_CENTER,.justify=CUI_JUSTIFY_CENTER};
        cui_box_begin(ui,&b);
        if (P.poster.tex) cui_canvas(ui,"cover",CUI_FILL,CUI_FILL,paint_poster,&P.poster,sizeof P.poster);
        else cui_icon(ui,CUI_ICON_MUSIC,compact?32:48,CUI_COLOR_ACCENT);
        cui_box_end(ui);
        ui_box_s(ui,CUI_COLUMN,CUI_FILL,CUI_FIT,6) {
            ui_txt_fill(ui,*t->title?t->title:title,CUI_FONT_MEDIUM,compact?16:18,CUI_COLOR_FOREGROUND,CUI_TEXT_LEFT,true);
            if (*by) ui_txt_fill(ui,by,CUI_FONT_BODY,14,CUI_COLOR_TEXT_SECONDARY,CUI_TEXT_LEFT,true);
            ui_txt_fill(ui,tech,CUI_FONT_BODY,12,CUI_COLOR_TEXT_MUTED,CUI_TEXT_LEFT,true);
        }
    }
}
static void rail(cui_ctx *ui,cui_rect r,void *arg) {
    bool sound=*(bool *)arg;
    float ratio=sound?(P.muted?0:P.volume):P.position/fmaxf(.001f,P.reply.duration);
    float radius=inside(r,ui->mx,ui->my)?7:6;
    r.x+=7; r.w-=14; r.y+=r.h/2-2; r.h=4;
    cui_draw_rect(ui,r,CUI_CORNERS(2),cui_color_of(ui,CUI_COLOR_BORDER_STRONG));
    r.w*=ratio;
    cui_draw_rect(ui,r,CUI_CORNERS(2),cui_color_of(ui,CUI_COLOR_ACCENT));
    cui_vec2 center_point={r.x+r.w,r.y+2};
    cui_draw_circle(ui,center_point,radius+.5f,cui_color_of(ui,CUI_COLOR_BORDER_STRONG));
    cui_draw_circle(ui,center_point,radius,CUI_RGB(0xffffff));
}
static DFM_NOINLINE cui_rect slider(bool sound) {
    cui_ctx *ui=A.ui;
    const char *id=sound?"Volume":"Seek";
    cui_canvas_result r=cui_canvas(ui,id,sound?CUI_PX(72):CUI_FILL,CUI_PX(28),rail,&sound,sizeof sound);
    if (r.hovered) cui_set_cursor(ui,CUI_CURSOR_HAND);
    if (r.rect.w>14 && (r.pressed || (ui->mdown[0] && ui->active==cui_make_id(ui,id)))) {
        float v=fmaxf(0,fminf(1,(r.mouse.x-7)/(r.rect.w-14)));
        if (sound) volume(v); else seek_to(v*P.reply.duration);
        cui_request_redraw(ui);
    }
    return r.rect;
}
static DFM_NOINLINE void clock_label(float sec) {
    int t=(int)sec;
    char s[32];
    snprintf(s,sizeof s,"%d:%02d",t/60,t%60);
    pv_text_ex(s,0,12,CUI_COLOR_TEXT_SECONDARY,CUI_PX(P.reply.duration>=6000?48:38),CUI_TEXT_CENTER,true,CUI_DIRECTION_LTR);
}
static void transport(float width) {
    bool mute=P.muted || P.reply.silent;
    P.play=icon_button(PAUSE,P.paused?CUI_ICON_PLAY:CUI_ICON_PAUSE,P.paused?"Play (Space)":"Pause (Space)",false,false,true);
    clock_label(P.position);
    P.scrub=slider(false);
    clock_label(P.reply.duration);
    rule(true);
    P.mute=icon_button(MUTE,mute?CUI_ICON_VOLUME_X:CUI_ICON_VOLUME_2,
                       P.reply.silent?"No audio output device":mute?"Unmute (M)":"Mute (M)",false,false,true);
    P.volume_bar=width>=480?slider(true):(cui_rect){0};
}
static const char *svg_note(void) {
    return P.svg_failed?"Couldn't render SVG \xe2\x80\x94 showing source":"Text omitted in vector view";
}
static void pill(bool wide,float width) {
    cui_ctx *ui=A.ui;
    char size[48],s[160];
    fs_format_size(size,sizeof size,P.entry.size);
    bool bin=A.loc==LOC_TRASH;
    float dock=fminf(width-16,bin && wide?960:660);
    cui_box pb={.dir=CUI_ROW,.width=media()?CUI_PX(dock):CUI_FIT,.max_width=width-16,.height=CUI_PX(wide?36:32),
                .align=CUI_ALIGN_CENTER,.gap=4,.pad_x=8,.radius=wide?14:10,.border=1,.bg=CUI_COLOR_SURFACE_RAISED,
                .elevation=wide?CUI_ELEVATION_RAISED:CUI_ELEVATION_NONE};
    cui_box_begin(ui,&pb);
        if (P.kind==PV_SVG) {
            static const char *labels[]={"Preview","Source"};
            cui_id tid=cui_make_id(ui,"svg-view");
            cui_box sb={.id="svg-view",.dir=CUI_ROW,.width=CUI_FIT,.height=CUI_FIT,.pad_x=2,.gap=2,
                        .align=CUI_ALIGN_CENTER,.radius=8,.border=1,.border_color=CUI_COLOR_BORDER,.bg=CUI_COLOR_SURFACE};
            cui_box_begin(ui,&sb);
            for (int k=0;k<2;k++) {
                bool active=(P.source==k);
                if (ui_btn_i(ui,labels[k],NULL,NULL,NULL,active?CUI_BUTTON_SECONDARY:CUI_BUTTON_GHOST,CUI_SIZE_SM,CUI_FIT,false) && !active && !P.svg_failed)
                    queue(TOGGLE);
            }
            cui_box_end(ui);
            P.toggle=cui_get_rect(ui,tid);
            if ((P.omitted || P.svg_failed) && wide && (!bin || width>840))
                pill_text(svg_note(),CUI_COLOR_TEXT_MUTED);
            rule(true);
        }
        if (media()) transport(width);
        else if (zoomable()) {
            imgdec_result *r=&P.image.info;
            if (P.kind==PV_PDF) {
                cui_push_id_int(ui,1);
                if (P.reply.pages>1) icon_button(PREV_PAGE,CUI_ICON_CHEVRON_LEFT,"Previous Page (Page Up)",false,P.page<=1,true);
                snprintf(s,sizeof s,"%u / %u",P.page,P.reply.pages);
                pill_text(s,CUI_COLOR_TEXT_SECONDARY);
                if (P.reply.pages>1) icon_button(NEXT_PAGE,CUI_ICON_CHEVRON_RIGHT,"Next Page (Page Down)",false,P.page>=P.reply.pages,true);
                cui_pop_id(ui);
                rule(true);
            }
            if (r->frames>1) {
                icon_button(PAUSE,P.paused?CUI_ICON_PLAY:CUI_ICON_PAUSE,P.paused?"Play (P)":"Pause (P)",false,false,true);
                snprintf(s,sizeof s,"%s" DOT "%u / %u",!_stricmp(fs_ext_of(P.name),"gif")?"GIF":"WebP",r->frame+1,r->frames);
                pill_text(s,CUI_COLOR_TEXT_SECONDARY);
                rule(true);
            }
            icon_button(MINUS,CUI_ICON_MINUS,"Zoom Out (-)",false,false,true);
            snprintf(s,sizeof s,P.zoom || P.kind!=PV_IMAGE?"%.0f%%":"Fit",P.zoom?P.zoom*100:100);
            if (ui_btn_i(ui,s,NULL,"Fit (0)",NULL,CUI_BUTTON_GHOST,CUI_SIZE_SM,CUI_PX(54),false)) queue(FIT);
            icon_button(PLUS,CUI_ICON_PLUS,"Zoom In (+)",false,false,true);
            if (wide && P.kind!=PV_SVG) {
                rule(true);
                snprintf(s,sizeof s,"%d \xc3\x97 %d" DOT "%s",r->src_w,r->src_h,size);
                pill_text(P.kind==PV_PDF?size:s,CUI_COLOR_TEXT_SECONDARY);
            }
        } else if (text_view()) {
            preview_text *t=&P.data->text;
            if (t->truncated) snprintf(s,sizeof s,"%s" DOT "256 KB shown" DOT "%s",t->encoding,size);
            else snprintf(s,sizeof s,"%s" DOT "%d %s" DOT "%s",t->encoding,t->lines,t->lines==1?"line":"lines",size);
            if (!P.source) pill_text(s,CUI_COLOR_TEXT_SECONDARY);
            if (*t->text) {
                if (!P.source) rule(true);
                if (ui_btn_i(ui,"Copy Text",CUI_ICON_COPY,"Copy Text (Ctrl+C)",NULL,CUI_BUTTON_GHOST,CUI_SIZE_SM,CUI_FIT,false)) queue(COPY_TEXT);
            }
        } else {
            snprintf(s,sizeof s,"ZIP" DOT "%llu entries" DOT "%s compressed",P.data->zip.count,size);
            pill_text(s,CUI_COLOR_TEXT_SECONDARY);
        }
        if (wide && bin) {
            rule(true); pill_text("In Trash" DOT "Original:",CUI_COLOR_TEXT_SECONDARY);
            float max_path=fminf(300,width-(P.kind==PV_SVG?720:P.image.info.frames>1?624:media()?630:500));
            max_path=fmaxf(32,max_path);
            fit_label(P.original,max_path,12,CUI_COLOR_TEXT_SECONDARY);
        }
    cui_box_end(ui);
}

void preview_view(void) {
    cui_ctx *ui=A.ui;
    cui_vec2 vp=cui_viewport_size(ui);
    bool wide=vp.x>=NARROW_BELOW;
    float width=vp.x-(wide?128:16),bottom=wide?0:BAR_H;
    float height=vp.y-HEADER_H-bottom-(wide?24:16);
    bool note=P.kind==PV_SVG && !P.reply.error && (P.omitted || P.svg_failed) &&
              (!wide || (A.loc==LOC_TRASH && vp.x<=840));
    if (note) height-=20;
    poll(width,height-(wide?48:P.kind>=PV_PDF?36:0));
    bool strip=P.ready && !P.reply.error && (P.kind>=PV_PDF || (P.kind==PV_IMAGE && (wide || P.zoom || P.image.info.frames>1)) ||
                          (P.kind==PV_TEXT && (wide || P.data->text.truncated)) || (P.kind==PV_ZIP && wide));
    float lane=strip?(wide?48:36):0;
    height-=lane;
    P.stage=(cui_rect){wide?64:8,HEADER_H+(wide?16:8),width,height};
    ui_motion_sample scrim=ui_motion_step(&P.motion,1,cui_time(ui),UI_MOTION_MENU_S,0,0,app_animations());
    cui_color bg=cui_alpha(A.dark?CUI_RGB(0x060810):CUI_RGB(0xd2d9e8),scrim.t*0.93f);
    cui_focus_scope(ui,cui_make_id(ui,"preview"),true) {
        pv_col_bg(bg) {
            header(vp.x,wide);
            ui_box_s(ui,CUI_COLUMN,CUI_FILL,CUI_FILL,0) {
                ui_motion_inline_begin(ui,&P.motion,1,UI_MOTION_MENU_S,UI_MOTION_PANEL_A0,UI_MOTION_POP_DY);
                cui_box sr={.dir=CUI_ROW,.width=CUI_FILL,.height=CUI_FILL,.pad_top=wide?16:8,.pad_bottom=8,.pad_x=8,
                            .gap=wide?16:0,.align=CUI_ALIGN_CENTER};
                cui_box_begin(ui,&sr);
                    if (wide) { if (P.count>1) chevron(false,true); else cui_gap(ui,40); }
                    ui_box_p(ui,CUI_STACK,CUI_FILL,CUI_FILL,0,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                        if (P.reply.error) error_card(width,height);
                        else if (zoomable() || P.kind==PV_VIDEO) cui_canvas(ui,"preview-image",CUI_FILL,CUI_FILL,paint_image,NULL,0);
                        else if (P.kind==PV_AUDIO) audio_card(width,height);
                        else if (P.ready && (P.kind==PV_ZIP || text_view()))
                            sheet(fminf(width,text_view()?860:740),height,vp.x>=440);
                        else if (P.kind==PV_FOLDER || P.kind==PV_LINK || P.kind==PV_INFO) card(width,height);
                        if (!P.held && !P.ready && cui_time(ui)-P.since>=0.15 && P.kind!=PV_LINK && P.kind!=PV_FOLDER && P.kind!=PV_INFO)
                            cui__spinner_node(ui,18,CUI_C(ui,TEXT_SECONDARY));
                    }
                    if (wide) { if (P.count>1) chevron(true,true); else cui_gap(ui,40); }
                cui_box_end(ui);
                if (note) {
                    ui_box_p(ui,CUI_ROW,CUI_FILL,CUI_PX(20),0,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                        pill_text(svg_note(),CUI_COLOR_TEXT_SECONDARY);
                    }
                }
                if (strip) {
                    ui_box_p(ui,CUI_ROW,CUI_FILL,CUI_PX(lane),0,0,0,CUI_ALIGN_CENTER,CUI_JUSTIFY_CENTER) {
                        pill(wide,vp.x);
                    }
                }
                if (!wide) {
                    rule(false);
                    pv_bar(BAR_H-1,8,4,CUI_COLOR_SURFACE) {
                        if (P.count>1) { chevron(false,false); chevron(true,false); }
                        cui_spacer(ui); actions(false);
                    }
                }
            }
        }
    }
}

/* cui_app_frame presented the preceding frame. Record its QPC timestamp
 * before the next input or decoder result can change the displayed item. */
void preview_frame_log(FILE *f,cui_app *app) {
    char source=P.image.tex?'I':P.poster.tex?'T':
                P.ready && P.kind==PV_INFO && P.data && P.data->done && P.data->reason?'E':'-';
    fprintf(f,"V %.7f %d %u %c\n",app->last_present,P.i+1,P.image.info.frame,source);
}

void preview_snapshot(FILE *f) {
    static const char *names[]={"fallback","folder","shortcut","image","text","zip","pdf","svg","video","audio"};
    static const char *errors[]={"","locked","pdf","unsupported","no-audio","crash"};
    fprintf(f,",\"preview\":{\"open\":%d,\"kind\":\"%s\",\"path\":",P.open,names[P.kind]);
    json_text(f,P.path); fputs(",\"original\":",f); json_text(f,P.original); fputs(",\"name\":",f); json_text(f,P.name);
    fprintf(f,",\"index\":%d,\"count\":%d,\"ready\":%d,\"paused\":%d,\"zoom\":%.3f,\"pan\":[%.1f,%.1f],"
              "\"width\":%d,\"height\":%d,\"alpha\":%d,\"frame\":%u,\"frames\":%u,\"cached\":%d,"
              "\"prefetched\":%d,\"decode_ms\":%.3f,\"exists\":%d,\"target\":",
            P.open?P.i+1:0,P.count,P.ready,P.paused,P.zoom,P.pan_x,P.pan_y,P.image.info.src_w,P.image.info.src_h,
            P.image.info.has_alpha,P.image.info.frame,P.image.info.frames,P.cached,
            !!P.adjacent[0].tex+!!P.adjacent[1].tex,P.decode_ms,P.exists);
    json_text(f,P.target);
    fprintf(f,",\"error\":\"%s\",\"page\":%u,\"pages\":%u,\"source\":%d,\"omitted\":%d,\"svg_failed\":%d,"
              "\"muted\":%d,\"volume\":%.2f,\"duration\":%.3f,\"position\":%.3f,\"ended\":%d,\"title\":",
            errors[P.reply.error],P.reply.page,P.reply.pages,P.source,P.omitted,P.svg_failed,
            P.muted,P.volume,P.reply.duration,P.position,P.reply.ended);
    json_text(f,P.tags.title);
    ui_snap_rect(f,"retry",P.retry); ui_snap_rect(f,"scrub",P.scrub); ui_snap_rect(f,"volume_bar",P.volume_bar);
    ui_snap_rect(f,"play",P.play); ui_snap_rect(f,"mute",P.mute); ui_snap_rect(f,"toggle",P.toggle);
    preview_load *j=P.data && P.data->done?P.data:NULL;
    fprintf(f,",\"truncated\":%d,\"lines\":%d,\"rows\":%d,\"entries\":%llu,\"items\":%d,\"reason\":",
            j && j->text.truncated,j?j->text.lines:0,j?j->text.count:0,j?j->zip.count:0,j?j->items:0);
    json_text(f,j && j->reason?j->reason:"");
    fprintf(f,",\"scroll\":%.1f",ui_scroll_pos(SHEET));
    ui_snap_rect(f,"content",P.content); ui_snap_rect(f,"restore",P.restore); ui_snap_rect(f,"close",P.close);
    ui_snap_rect(f,"cta",P.open_button); ui_snap_rect(f,"star",P.star); ui_snap_rect(f,"delete",P.trash);
    ui_snap_rect(f,"location",P.location);
    fputc('}',f);
}
