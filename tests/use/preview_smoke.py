"""Exercise Preview on an isolated Windows desktop with the real input driver."""
import ctypes as C
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid
import zipfile

ROOT = Path(__file__).resolve().parents[2]
TASK = ROOT / '.agent-work/preview-p23'
os.environ.setdefault('DFM_USE_WORK', str(TASK / 'preview'))
os.environ.setdefault('DFM_EXE', str(TASK / 'build/raw/MinSizeRel/dio-file-manager.exe'))
os.environ['DFM_TEST_PREVIEW_MUTE']='1'
import input_smoke as base
import dnd_smoke as dnd
from chrome_smoke import Geo, HTMAXBUTTON, HTCAPTION, WM_NCPRESS, WM_NCLBUTTONUP, WM_NCMOUSEMOVE, lp
from watch_smoke import core_hz, cycles
from compare_smoke import memory, qpc, qpf
from PIL import Image, ImageDraw

WORK = base.WORK
CAP = TASK / 'captures'
CTRL = (17,)
SPACE, ESC, RIGHT, LEFT, DOWN = 32, 27, 39, 37, 40
FOLDER = 'گزارش‌ها'
IMAGE = '01-Lake_Damavand_2026.jpg'
ALPHA = '02-شفاف.png'
TEXT = '03-گزارش_مالی_فصل_چهارم_2026_نهایی.md'
ZIP = '04-Release_v0.2_Assets.zip'
PARAGRAPH = '''# گزارش تغییرات ۰.۲ — حالت نمایش سریع

با فشردن کلید Space روی هر فایل در پوشه، جستجو یا سطل زباله،
پیش‌نمایش فایل بدون نیاز به باز شدن برنامه اجرا می‌شود.

typedef struct preview_item {
    char path[FS_PATH_MAX];
    uint64_t mtime, size;
    bool truncated_256k;
} preview_item;

مثال ترکیبی برای نام فایل‌های فارسی و متن انگلیسی
این خط بلند فارسی باید در یک پنجره کوچک روی چند سطر قرار بگیرد و همه بخش‌های آن از راست به چپ و خوانا بمانند.

#define MAX_BYTES 299999
'''


def fixtures():
    d = WORK / uuid.uuid4().hex[:8]
    d.mkdir()
    folder = d / FOLDER
    folder.mkdir()
    for i in range(24):
        (folder/f'report-{i}.txt').write_text('data' * 150, encoding='utf-8')
    im = Image.new('RGB', (1600, 1000))
    draw = ImageDraw.Draw(im)
    for y in range(1000):
        v = 1 - abs(y-490)/510
        draw.line((0, y, 1600, y), fill=(int(22+214*v*v), int(36+99*v), int(76+44*v)))
    draw.ellipse((1115, 335, 1245, 465), fill='#ffedbd')
    for offset, colour in [(0, '#595477'), (88, '#323552'), (180, '#19243f')]:
        draw.polygon([(0, 512+offset), (360+offset, 214+offset), (650+offset, 410+offset),
                      (890+offset, 314+offset), (1200+offset, 488+offset), (1600, 390+offset),
                      (1600, 730), (0, 730)], fill=colour)
    exif = Image.Exif()
    exif[274] = 6
    im.transpose(Image.Transpose.ROTATE_90).save(d/IMAGE, exif=exif, quality=92)
    im = Image.new('RGBA', (720, 720))
    draw = ImageDraw.Draw(im)
    for n, c in [(92, '#8ab4ff'), (124, '#5b63e688'), (242, '#b7d3ff')]:
        draw.ellipse((n,n,720-n,720-n), outline=c, width=22)
    draw.rounded_rectangle((280,280,440,440), radius=36, fill='#8ab4ffaa')
    im.save(d/ALPHA)
    (d/TEXT).write_text(PARAGRAPH,encoding='utf-8')
    with zipfile.ZipFile(d/ZIP,'w',zipfile.ZIP_DEFLATED) as z:
        for name in ['docs/', 'docs/design.md', FOLDER+'/', FOLDER+'/گزارش_نهایی_۱۴۰۴.pdf',
                     FOLDER+'/خلاصه.txt', 'src/', 'src/ui_preview.c', 'src/preview_core.h', 'CMakeLists.txt']:
            z.writestr(name,b'' if name.endswith('/') else b'data'*1920)
    frames = []
    for x in (12,64,116):
        frame = Image.new('RGBA',(192,128))
        ImageDraw.Draw(frame).rectangle((x,25,x+48,90),fill='#5b63e6')
        frames.append(frame)
    frames[0].save(d/'05.gif',save_all=True,append_images=frames[1:],duration=[80,140,110],disposal=[2,3,2],loop=0)
    shutil.copyfile(ROOT/'docs/media/film.webp',d/'06.webp')
    with (d/'07.log').open('wb') as f:
        f.write((PARAGRAPH.encode('utf-8') + b'a'*600 + b'\n')*320)
        f.truncate(105*1024*1024)
    (d/'08.txt').touch()
    (d/'09binary').write_bytes(b'bin\0ary')
    with zipfile.ZipFile(d/'10.zip','w'):
        pass
    (d/'11.zip').write_bytes(b'PK\x03\x04broken')
    (d/'12.pdf').write_bytes(b'unsupported')
    recent=d.parent/('recent-'+d.name)
    recent.mkdir()
    # Keep Just Made listening to the fixture. Unrelated disk activity from
    # other builds is measurable even with an idle, closed Preview.
    os.environ.update(DFM_TEST_RECENT=str(recent), DFM_PREVIEW_FIX=str(d), DFM_TEST_FRESH_ONLY=str(d))
    script = WORK/'tmp/links.ps1'
    script.write_text(r'''
$s = New-Object -ComObject WScript.Shell
foreach ($name in '13','14') {
    $l = $s.CreateShortcut((Join-Path $env:DFM_PREVIEW_FIX ($name + '.lnk')))
    $l.TargetPath = Join-Path $env:DFM_PREVIEW_FIX ($name + '.txt')
    $l.Save()
}
''', encoding='utf-8')
    (d/'13.txt').write_text('shortcut target')
    subprocess.run(['powershell','-NoProfile','-NonInteractive','-File',str(script)],
                   check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    shutil.copyfile(d/'13.lnk',recent/'test.lnk')
    for i in range(20-len(list(d.iterdir()))):
        (d/f'tail-{i}.txt').touch()
    return d


def mid(r):
    x,y,w,h=r
    assert w>0 and h>0,r
    return x+w/2,y+h/2


class App(base.App):
    def presented(self):
        # Timestamp of the actual CUI present, in the same QPC domain as input.
        lines=Path(str(self.base)+'.frames').read_text().splitlines()
        return [(float(t),int(item),int(frame),source)
                for tag,t,item,frame,source in (s.split() for s in lines if s.startswith('V '))]

    def first_paint(self,key,name,source,budget):
        self.wait_unminimized()
        start=qpc()/qpf()
        self.msg(0x100,key,1)
        time.sleep(.06)
        self.msg(0x101,key,0xc0000001)
        p=self.ready(name,'image')
        paints=[e for e in self.presented() if e[0]>=start and e[1]==p['index']]
        assert paints and paints[0][3]==source,paints[:4]
        ms=(paints[0][0]-start)*1000
        print('Thumbnail' if source=='T' else 'Forward prefetch',name,'first present ms',round(ms,3),flush=True)
        assert 0<ms<budget,ms
        return p

    def size(self,w,h):
        for _ in range(6):
            c=self.state()['chrome']
            ww,cl=c['window'],c['client']
            def delta(i):
                return ww[i+2]-ww[i]-(cl[i+2]-cl[i])
            if (cl[2]-cl[0],cl[3]-cl[1])==(w,h):
                return
            assert base.U.SetWindowPos(self.hwnd,None,40,40,w+delta(0),h+delta(1),0x14)
            time.sleep(.25)
        raise AssertionError(c)

    def pv(self):
        return self.state()['preview']

    def ready(self,name=None,kind=None):
        self.until('Never ready '+str(name),lambda:self.pv()['ready'])
        p=self.pv()
        assert p['open'] and (not name or p['name']==name) and (not kind or p['kind']==kind),p
        return p

    def capture(self,label):
        time.sleep(.32)
        s=self.snap()
        shutil.copyfile(str(self.base)+'.png',CAP/f'{self.theme}-{label}.png')
        p=s['preview']
        print('Capture', self.theme, label, p['kind'], p['index'], 'of', p['count'],
              p['width'], p['height'], p['decode_ms'], 'ms',flush=True)
        assert not s['pill_rect'][2] and not s['pill']
        return s

    def step(self,name,kind):
        self.key(RIGHT)
        return self.ready(name,kind)

    def sidebar(self,key):
        row=next(row for row in self.state()['sbrows'] if row['key']==key)
        self.click(*mid(row['r']))
        return self.wait_ready()

    def idle(self):
        f=Path(str(self.base)+'.frames')
        time.sleep(2)
        count=f.stat().st_size
        start=cycles(self.proc.pid)
        time.sleep(2)
        cpu=(cycles(self.proc.pid)-start)*50/core_hz()
        assert count==f.stat().st_size, f.read_text().splitlines()[-4:]
        print('Idle 2s, 0 frames, CPU estimate %.5f%%'%cpu,flush=True)
        assert cpu<.1


def visuals(d,theme):
    a=App('visual-'+theme,d,theme=theme)
    try:
        a.size(1080,720)
        a.cell(0)
        a.key(SPACE)
        assert a.ready(FOLDER,'folder')['items']==24
        a.capture('folder')
        a.size(360,280)
        a.capture('narrow-folder')
        a.size(1080,720)
        p=a.step(IMAGE,'image')
        assert (p['width'],p['height'])==(1600,1000),p
        a.capture('image')
        a.size(360,280)
        a.capture('narrow-image')
        a.size(1080,720)
        p=a.step(ALPHA,'image')
        assert p['alpha'],p
        a.capture('alpha')
        p=a.step(TEXT,'text')
        a.capture('text-rtl')
        a.size(360,280)
        assert a.capture('narrow-text-rtl')['preview']['rows']>p['rows']
        a.size(1080,720)
        z=a.step(ZIP,'zip')
        assert z['entries']==9 and z['decode_ms']<30,z
        a.capture('zip')
        a.key(ESC)
        a.cell(10)
        a.key(SPACE)
        assert a.ready('10.zip')['index']==11
        a.capture('counter')
        a.size(360,280)
        a.capture('narrow-counter')
        a.key(ESC)
    finally:
        a.close()



def clipboard():
    from clipboard_guard import U,K,open_clipboard
    open_clipboard(None)
    try:
        h=U.GetClipboardData(13)
        assert h
        text=K.GlobalLock(h)
        try:
            return C.wstring_at(text).replace('\r\n','\n')
        finally:
            K.GlobalUnlock(h)
    finally:
        U.CloseClipboard()


def routing(d):
    a=App('details',d,view='list')
    try:
        x,y,w,h=a.state()['row']
        a.click(x+90,y+h/2)
        assert a.state()['selection']==[FOLDER]
        a.key(SPACE,CTRL)
        assert not a.pv()['open'] and not a.state()['selected']
        a.key(SPACE)
        a.ready(FOLDER)
        a.key(LEFT)
        assert a.pv()['index']==1
        responses=[]
        for key in [RIGHT]*5+[LEFT]:
            a.msg(0x100,key,1)
            end=time.monotonic()+.045
            while time.monotonic()<end:
                responses.append(a.msg(0))
                time.sleep(.005)
            a.msg(0x101,key,0xc0000001)
        print('Rapid cycling WM_NULL',len(responses),'samples, max ms',max(responses)*1000,flush=True)
        assert max(responses)<.05
        time.sleep(.15)
        assert a.ready(ZIP)['index']==5
        a.key(ESC)
        s=a.state()
        assert not s['preview']['open'] and s['cursor']==4 and s['selection']==[ZIP],s['preview']
        a.key(DOWN)
        assert a.state()['selection']==['05.gif'],a.state()['selection']
        a.key(SPACE)
        a.key(35,CTRL)
        a.key(RIGHT)
        assert a.pv()['index']==20
        a.key(36,CTRL)
        assert a.pv()['index']==1
        a.key(SPACE)
        assert not a.pv()['open']
    finally:
        a.close()

    a=App('routing',d)
    try:
        a.cell(1)
        a.cell(2,CTRL)
        selection=a.state()['selection']
        assert len(selection)==2
        a.key(SPACE)
        a.ready()
        a.key(ESC)
        assert a.state()['selection']==selection
        a.rclick(*a.cell_xy(2))
        a.menu_choose('Compare Pictures')
        assert a.state()['cmp']['open']
        a.key(SPACE)
        assert not a.pv()['open']
        a.key(ESC)
        a.cell(3)
        a.rclick(*a.cell_xy(3))
        labels=[r['label'] for r in a.state()['cascades'][0]['rows']]
        assert labels[2]=='Preview',labels
        a.menu_choose('Preview')
        a.ready(TEXT,'text')
        for c in 'abc':
            a.msg(0x102,ord(c))
        a.key(70,CTRL)
        a.key(65,CTRL)
        a.key(113)
        a.key(LEFT,(18,))
        s=a.state()
        assert s['selection']==[TEXT] and s['preview']['open'] and not s['search'] and not s['typing']
        with base.preserved_clipboard(a.hwnd):
            a.key(67,CTRL)
            assert clipboard()==PARAGRAPH
            a.key(67,(17,16))
            assert clipboard()==str(d/TEXT)
        a.msg(0x20c,1<<16,a.point(400,200))
        time.sleep(.2)
        assert not a.pv()['open'] and a.state()['path']==str(d)
        a.key(SPACE)
        a.ready(TEXT)
        a.key(13)
        assert not a.pv()['open'] and TEXT in Path(str(a.base)+'.opened').read_text(encoding='utf-8')
        a.cell(0)
        a.key(SPACE)
        a.ready(FOLDER)
        a.key(13)
        assert not a.pv()['open'] and a.wait_ready()['path']==str(d/FOLDER)
    finally:
        a.close()


def image_controls(d):
    a=App('images',d)
    try:
        a.size(1080,720)
        a.cell(1)
        a.key(SPACE)
        p=a.ready(IMAGE)
        a.idle()
        g=Geo(a)
        assert g.hit(a,515,23)==HTCAPTION and g.hit(a,*g.mid(g.c['buttons'][1]))==HTMAXBUTTON
        pos=lp(*g.px(*g.mid(g.c['buttons'][1])))
        a.msg(WM_NCMOUSEMOVE,HTMAXBUTTON,pos)
        a.msg(WM_NCPRESS,HTMAXBUTTON,pos)
        a.msg(WM_NCLBUTTONUP,HTMAXBUTTON,pos)
        a.until('maximize',lambda:base.U.IsZoomed(a.hwnd))
        assert a.pv()['open']
        a.msg(0x112,0xf120)
        a.until('restore',lambda:not base.U.IsZoomed(a.hwnd))
        a.click(*mid(p['close']))
        assert not a.pv()['open']
        time.sleep(.4)
        a.first_paint(SPACE,IMAGE,'T',16)
        # The previous neighbor is a folder. Only the never-displayed PNG can be ready.
        a.until('no forward prefetch',lambda:a.pv()['prefetched']==1)
        assert a.first_paint(RIGHT,ALPHA,'I',20)['cached']
        a.key(LEFT)
        p=a.ready(IMAGE)
        assert p['cached'] and p['decode_ms']<20,p
        print('Reused previous image',p['decode_ms'],'ms',flush=True)
        a.key(RIGHT)
        assert a.ready(ALPHA)['cached']
        a.msg(0x200,0,a.point(540,350))
        a.msg(0x20a,120<<16)
        time.sleep(.25)
        z=a.pv()['zoom']
        assert z>0,z
        a.msg(0x20a,120<<16|8)
        time.sleep(.25)
        assert a.pv()['zoom']>z
        a.key(0xbb)
        a.msg(0x201,1,a.point(540,350))
        time.sleep(.05)
        a.msg(0x200,1,a.point(100,300))
        time.sleep(.12)
        a.msg(0x202,0,a.point(100,300))
        time.sleep(.1)
        assert a.pv()['pan'][0]!=0
        a.key(48)
        assert a.pv()['zoom']==0
        a.click(530,342)
        a.click(530,342)
        assert a.pv()['zoom']>0
        a.key(48)
        a.msg(0x201,1,a.point(110,220))
        time.sleep(.05)
        a.msg(0x200,1,a.point(200,220))
        time.sleep(.05)
        a.msg(0x202,0,a.point(200,220))
        assert a.pv()['open']
        a.click(105,220)
        assert not a.pv()['open']
    finally:
        a.close()


def changes(a,index):
    seen=[]
    for t,item,frame,source in a.presented():
        if item==index and source=='I' and (not seen or frame!=seen[-1][1]):
            seen.append((t,frame))
    return seen


def cadence(frames,delays,name):
    elapsed=(frames[-1][0]-frames[0][0])*1000
    expected=sum(delays)
    print(name,len(frames)-1,'transitions, expected ms',expected,'presented',round(elapsed,2),flush=True)
    # Allow timer granularity and one delayed present, not a decode delay per frame.
    assert abs(elapsed-expected)<=max(40,expected*.05),frames
    for i,delay in enumerate(delays):
        assert abs((frames[i+1][0]-frames[i][0])*1000-delay)<50,frames


def animation(d):
    folder=d.parent/('motion-'+d.name)
    folder.mkdir()
    frames=[]
    for i,color in enumerate(('red','blue','lime','yellow')):
        frame=Image.new('RGBA',(240,120))
        ImageDraw.Draw(frame).rectangle((10+60*i,30,50+60*i,90),fill=color)
        frames.append(frame)
    delays=[80,140,110,90]
    for name,options,passes in [('once.gif',{},1),('repeat.gif',dict(loop=1),2),
                                ('once.webp',dict(loop=1,lossless=True),1),
                                ('repeat.webp',dict(loop=2,lossless=True),2)]:
        path=folder/name
        if path.suffix=='.gif':
            options.update(disposal=[1,3,2,2])
        # Use an explicit opaque background in WebP. With only transparent
        # cropped-away pixels, codecs disagree about the implicit background.
        source=frames if path.suffix=='.gif' else [f.convert('RGB') for f in frames]
        source[0].save(path,save_all=True,append_images=source[1:],duration=delays,**options)
        a=App('anim-'+name,folder)
        try:
            a.cell(a.state()['names'].index(name))
            a.key(SPACE)
            time.sleep(sum(delays)*passes/1000+.25)
            p=a.ready(name,'image')
            seen=changes(a,p['index'])
            assert [i for _,i in seen]==list(range(4))*passes,(name,seen)
            cadence(seen,(delays*passes)[:-1],name)
            assert p['paused'] and p['frame']==3,p
            a.idle()
            # Compare the real rendered patches and cleared areas to Pillow's
            # independent compositing of the encoded file, including restore-previous.
            with Image.open(path) as reference:
                colors=[]
                for i in range(4):
                    a.key(0xbe)
                    a.until('manual frame',lambda:a.pv()['frame']==i)
                    state=a.snap()
                    assert state['preview']['frame']==i
                    reference.seek(i)
                    expected=reference.convert('RGBA')
                    x,y,w,h=state['preview']['content']
                    scale=state['chrome']['scale']
                    with Image.open(str(a.base)+'.png') as rendered:
                        for col in (30,90,150,210):
                            *rgb,alpha=expected.getpixel((col,60))
                            actual=rendered.getpixel((round((x+w*col/240)*scale),round((y+h/2)*scale)))[:3]
                            if alpha:
                                assert max(abs(c-r) for c,r in zip(actual,rgb))<12,(name,i,col,actual,rgb)
                                colors.append(actual)
                            else:
                                assert min(actual)>200 and max(actual)-min(actual)<25,(name,i,col,actual)
                    if name=='repeat.gif':
                        shutil.copyfile(str(a.base)+'.png',CAP/f'light-disposal-{i}.png')
                assert len(set(colors))>=4,colors
            print(name,'rendered patches, disposal and final idle passed',flush=True)
        finally:
            a.close()


def pages(a, row):
    p=a.pv()
    # Independent bounds from the visible sheet, its fixed header and two gaps.
    w,h=p['content'][2:]
    height=h-(56 if p['kind']=='zip' and w<480 else 44)-24
    assert p['scroll']==0 and (p['truncated'] or p['kind']=='zip'),p
    offsets=[0]
    for key in (34,34,33,33):
        a.key(key)
        time.sleep(.3)
        offsets.append(a.pv()['scroll'])
        delta=(offsets[-1]-offsets[-2])*(1 if key==34 else -1)
        assert height-2*row<=delta<=int(height//row)*row,(height,row,offsets)
    assert offsets[-1]==0 and offsets[1]==offsets[-2],offsets
    print(p['kind'],'PageDown/PageUp, row height',row,'offsets',offsets,flush=True)


def formats(d):
    a=App('formats',d)
    try:
        a.cell(5)
        a.key(SPACE)
        for name in ('05.gif','06.webp'):
            p=a.ready(name,'image')
            n=p['frames']
            assert n>1,p
            if name=='06.webp':
                # Do not request snapshots or drive the app during this interval.
                time.sleep(2.3)
                a.pv()
                frames=changes(a,p['index'])
                assert [i for _,i in frames[:21]]==list(range(21)),frames
                with Image.open(d/name) as film:
                    delays=[]
                    for i in range(20):
                        film.seek(i)
                        film.load()
                        delays.append(film.info['duration'])
                cadence(frames[:21],delays,name)
            a.until('frames not advancing',lambda:a.pv()['frame']!=p['frame'])
            a.key(ord('P'))
            assert a.pv()['paused']
            a.idle()
            p=a.pv()
            a.key(0xbe)
            a.until('forward frame',lambda:a.pv()['frame']==(p['frame']+1)%n)
            a.key(0xbc)
            a.until('back frame',lambda:a.pv()['frame']==p['frame'])
            a.key(ord('K'))
            assert not a.pv()['paused']
            print('Playback and paused idle OK',name,n,flush=True)
            a.key(RIGHT)
        p=a.ready('07.log','text')
        print('105 MiB log',p['decode_ms'],'ms,',p['rows'],'rows',flush=True)
        assert p['truncated'] and p['decode_ms']<30
        pages(a,26)
        a.idle()
        assert not a.step('08.txt','text')['lines']
        a.capture('empty-text')
        assert a.step('09binary','fallback')['reason']=='Binary file — no text preview'
        assert a.step('10.zip','zip')['entries']==0
        assert a.capture('empty-zip-counter')['preview']['index']==11
        assert 'archive' in a.step('11.zip','fallback')['reason']
        a.capture('corrupt-zip')
        assert a.step('12.pdf','pdf')['error']=='pdf'
        assert a.step('13.lnk','shortcut')['exists']
        a.step('13.txt','text')
        assert not a.step('14.lnk','shortcut')['exists']
        a.key(LEFT)
        a.key(LEFT)
        p=a.ready('13.lnk')
        a.click(*mid(p['location']))
        a.until('not revealed',lambda:a.state()['selection']==['13.txt'])
        assert not a.pv()['open']
    finally:
        a.close()



def covered_drop(d):
    source=d.parent/('external-'+d.name+'.txt')
    source.write_text('external')
    a=App('covered',d)
    try:
        trash=dnd.row_xy(a,'@3')
        pane=dnd.bg_xy(a)
        assert dnd.enter(a,*trash,[source])['effect']==dnd.MOVE
        dnd.leave(a)
        a.cell(3)
        a.key(SPACE)
        a.ready(TEXT)
        for point in (trash,pane):
            assert not dnd.enter(a,*point,[source])['effect']
            assert not dnd.over(a,*point)['effect']
            assert not dnd.drop(a,*point)['drops']
            assert source.exists() and not (d/source.name).exists() and a.pv()['open']
    finally:
        a.close()


def delete_restore(d):
    folder=d.parent/('delete-'+d.name)
    folder.mkdir()
    target=folder/'b.txt'
    for name in ['a.txt','b.txt','c.txt']:
        (folder/name).write_text(name)
    from unittest.mock import patch
    with patch.dict(os.environ,DFM_TEST_LIST_DELAY_MS='200'):
        a=App('delete',folder)
    try:
        a.cell(0)
        a.cell(1,CTRL)
        a.key(SPACE)
        a.ready('b.txt')
        a.msg(0x100,46,1)
        time.sleep(.025)
        a.msg(0x101,46,0xc0000001)
        samples=[]
        def advanced():
            p=a.pv()
            samples.append((p['name'],p['kind'],p['reason']))
            assert p['open'] and not p['reason'] and p['kind']=='text',samples
            return p['name']=='c.txt' and p['ready']
        a.until('delete did not advance',advanced)
        assert samples[0][0]=='b.txt',samples
        paints=a.presented()
        assert paints and all(e[3]!='E' for e in paints),paints
        print('Delayed Delete, no error across',len(samples),'samples',flush=True)
        a.until('Undo toast missing',lambda:a.state()['toast_rect'][2]>0,3)
        s=a.snap()
        assert s['selection']==['c.txt'] and s['toast_rect'][2]>0 and not target.exists(),s['preview']
        assert sorted(f.name for f in folder.iterdir())==['a.txt','c.txt']
        a.key(90,CTRL)
        a.until('undo failed',target.exists)
        a.until('reload after undo',lambda:a.state()['count']==3)
        assert a.ready('c.txt')['index']==3
        a.key(46,(16,))
        assert a.state()['act']&4
        a.key(ESC)
        assert a.pv()['open'] and not (a.state()['act']&4)
        a.key(LEFT)
        assert a.ready('b.txt','text')['index']==2
    finally:
        a.close()

    single=d.parent/('single-'+d.name)
    single.mkdir()
    item=single/'only.txt'
    item.write_text('only')
    a=App('only',single)
    try:
        a.cell(0)
        a.key(SPACE)
        a.ready(item.name)
        a.key(46)
        a.until('last item',lambda:not a.pv()['open'])
        s=a.state()
        assert s['cursor']==-1 and s['count']==0 and not item.exists()
        a.key(90,CTRL)
        a.until('last item undo',item.exists)
        a.until('last item reload',lambda:a.state()['count']==1)
        a.cell(0)
        a.key(SPACE)
        a.ready(item.name)
        a.key(ord('S'))
        a.key(ESC)
        a.sidebar('starred')
        a.until('starred file missing',lambda:item.name in a.state()['names'])
        a.cell(a.state()['names'].index(item.name))
        a.key(SPACE)
        a.ready(item.name)
        a.click(*mid(a.pv()['star']))
        a.until('unstar failed',lambda:not a.pv()['open'])
    finally:
        a.close()


def trash(d,theme,kind='image'):
    fixture=d.parent/('bin-'+theme+d.name)
    fixture.mkdir()
    original=d/(IMAGE if kind=='image' else PDF)
    item=fixture/('Preview_'+uuid.uuid4().hex[:12]+original.suffix)
    shutil.copyfile(original,item)
    a=App('bin-'+theme,fixture,theme=theme)
    try:
        a.size(1080,720)
        a.cell(0)
        a.key(46)
        a.until('fixture trash',lambda:not item.exists() and not (a.state()['act']&2))
        a.sidebar('trash')
        a.key(36)
        for _ in range(a.state()['count']):
            if a.state()['selection']==[item.name]:
                break
            a.key(RIGHT)
        assert a.state()['selection']==[item.name]
        a.key(SPACE)
        p=a.ready(item.name,kind)
        assert Path(p['original'])==item and Path(p['path']).name.startswith('$R')
        assert p['width']==(1600 if kind=='image' else 800)
        a.key(13)
        assert a.pv()['open']
        a.key(46)
        assert a.state()['views']&1
        a.key(ESC)
        assert a.ready(item.name,kind)['open'] and not (a.state()['views']&1)
        a.until('Undo toast still visible',lambda:a.state()['toast_rect'][2]==0,12)
        if kind=='pdf':
            a.key(34)
            a.until('Trash PageDown',lambda:a.pv()['page']==2)
            capture_sizes(a,'trash-pdf')
        else:
            a.capture('trash')
        p=a.ready(item.name,kind)
        assert Path(p['original'])==item
        a.click(*mid(p['restore']))
        a.until('restore failed',item.exists,10)
        assert item.read_bytes()==original.read_bytes()
        a.until('restore rebind',lambda:a.pv()['name']!=item.name)
    finally:
        a.close()


def places(d):
    for loc in ('recent','other','fresh'):
        a=App('loc-'+loc,d,extra=('--loc',loc))
        try:
            if loc=='recent':
                a.cell(0)
                a.key(SPACE)
                a.ready('13.txt')
                a.key(46)
                assert a.pv()['open'] and (d/'13.txt').exists()
            else:
                a.key(SPACE)
                assert not a.pv()['open']
                a.rclick(340,160)
                assert all(row['label']!='Preview' for level in a.state()['cascades'] for row in level['rows'])
        finally:
            a.close()
    a=App('places',d)
    try:
        a.key(ord('3'),CTRL)
        time.sleep(.5)
        a.key(RIGHT)
        assert a.state()['selected']
        a.key(SPACE)
        a.ready()
        a.key(ESC)
        a.key(ord('1'),CTRL)
        a.key(ord('F'),CTRL)
        for c in '13.txt':
            a.msg(0x102,ord(c))
        a.until('search results',lambda:a.state()['search'] and a.state()['names'][:1]==['13.txt'])
        a.cell(0)
        a.key(SPACE)
        a.ready('13.txt')
    finally:
        a.close()
    a=App('columns',d,extra=('--zoom','1'))
    try:
        a.key(36)
        a.key(SPACE)
        a.ready()
    finally:
        a.close()


def watch(d):
    folder=d.parent/('watch-'+d.name)
    folder.mkdir()
    item=folder/'a.txt'
    item.write_text('initial')
    (folder/'b.txt').write_text('next')
    a=App('watch',folder)
    try:
        a.cell(0)
        a.key(SPACE)
        a.ready('a.txt')
        item.write_text('first\nsecond')
        a.until('edit missed',lambda:a.pv()['lines']==2)
        item.rename(folder/'z.txt')
        a.until('rename missed',lambda:a.pv()['name']=='b.txt')
        (folder/'b.txt').unlink()
        a.until('delete missed',lambda:a.pv()['name']=='z.txt')
        volume=(C.c_ulong*5)(20,2,0,1 << (ord(item.drive[0].upper())-65),0)
        a.msg(0x219,0x8001,C.addressof(volume))
        assert not a.pv()['open']
    finally:
        a.close()

    big=d.parent/('big-'+d.name)
    big.mkdir()
    item=big/'8k.png'
    Image.new('RGB',(7680,4320),'#358aba').save(item,compress_level=1)
    a=App('big',big,view='list')
    try:
        x,y,w,h=a.state()['row']
        a.click(x+90,y+h/2)
        time.sleep(.5)
        before=memory(a.proc)[0]
        a.msg(0x100,SPACE,1)
        worst=0
        until=time.monotonic()+1.3
        while time.monotonic()<until:
            worst=max(worst,a.msg(0))
            time.sleep(.005)
        a.msg(0x101,SPACE,0xc0000001)
        p=a.ready(item.name,'image')
        assert p['width']==7680 and worst<.05,(p,worst)
        live=memory(a.proc)[0]
        item.rename(big/'moved.png')
        a.until('large rename',lambda:a.pv()['name']=='moved.png')
        (big/'moved.png').unlink()
        a.until('external delete',lambda:not a.pv()['open'])
        time.sleep(.5)
        print('8K WM_NULL ms',worst*1000,'WS delta MiB',live-before,'retained',memory(a.proc)[0]-before,flush=True)
    finally:
        a.close()


def edge_formats(d):
    folder=d.parent/('edge-'+d.name)
    folder.mkdir()
    im=Image.new('RGB',(90,180),'#34517b')
    exif=Image.Exif()
    exif[274]=8
    im.save(folder/'1.png',exif=exif)
    with zipfile.ZipFile(folder/'2.jar','w') as z:
        for i in range(1200):
            z.writestr('folder-'+('ط'*56)+f'/{i}.txt','test')
    (folder/'3.txt').write_text('A'*16384)
    (folder/'4.txt').write_text('کاربر',encoding='utf-16')
    (folder/'5.7z').write_bytes(b'unknown')
    a=App('edge',folder)
    try:
        a.cell(0)
        a.key(SPACE)
        p=a.ready('1.png','image')
        assert (p['width'],p['height'])==(180,90)
        p=a.step('2.jar','zip')
        assert p['entries']==1200,p
        pages(a,36)
        a.key(35)
        time.sleep(.45)
        assert 16500<a.pv()['scroll']<18000
        assert a.step('3.txt','text')['rows']>100
        assert a.step('4.txt','text')['lines']==1
        with base.preserved_clipboard(a.hwnd):
            a.key(67,CTRL)
            assert clipboard()=='کاربر'
        a.step('5.7z','fallback')
        a.size(700,280)
        p=a.ready('5.7z','fallback')
        a.click(*mid(p['cta']))
        assert not a.pv()['open']
    finally:
        a.close()


def text_memory(d):
    # Measure in a fresh process without a preceding animation or an adjacent image.
    folder=d.parent/('log-'+d.name)
    folder.mkdir()
    os.link(d/'07.log',folder/'log.txt')
    a=App('memory',folder,view='list')
    try:
        x,y,w,h=a.state()['row']
        a.click(x+90,y+h/2)
        assert a.state()['selection']==['log.txt']
        time.sleep(.5)
        before=memory(a.proc)[0]
        a.key(SPACE)
        p=a.ready('log.txt','text')
        assert p['truncated'] and p['rows']>1000
        live,peak=memory(a.proc)
        print('Text MiB baseline',before,'live delta',live-before,'peak delta',peak-before,flush=True)
        assert (peak-before)*1048576<=25_000_000
    finally:
        a.close()


def minimize(d):
    a=App('motion',d)
    try:
        a.cell(5)
        a.key(SPACE)
        a.ready('05.gif')
        f=Path(str(a.base)+'.frames')
        a.msg(0x112,0xf020)
        time.sleep(.8)
        assert a.is_minimized()
        n=f.stat().st_size
        time.sleep(2)
        assert f.stat().st_size==n
        a.msg(0x112,0xf120)
        time.sleep(.4)
        start=a.ready('05.gif')['frame']
        a.until('restore playback',lambda:a.pv()['frame']!=start)
        a.msg(0x20c,2<<16,a.point(390,190))
        time.sleep(.15)
        assert not a.pv()['open']
    finally:
        a.close()


def compact_cards(d,theme):
    folder=WORK/('small-'+theme+d.name)
    folder.mkdir()
    names=['1-گزارش_مالی_فصل_چهارم_2026_نهایی.pdf','2-گزارش_مالی_فصل_چهارم_2026_نهایی.mp4','بکاپ.7z']
    for name in names:
        (folder/name).write_bytes(b'unknown type')
    a=App('narrow-'+theme,folder,theme=theme)
    try:
        a.cell(0)
        a.key(SPACE)
        a.size(360,280)
        for i,name in enumerate(names):
            if i:
                a.key(RIGHT)
            a.ready(name,['pdf','video','fallback'][i])
            p=a.capture('narrow-'+Path(name).suffix[1:])['preview']
            assert p['cta'][1]+p['cta'][3] <= 234 and p['cta'][1]>=46
    finally:
        a.close()


PDF = '01-گزارش_مالی_فصل_چهارم_2026_نهایی.pdf'
VIDEO = '07-فیلم_معرفی_مدیریت_فایل_2026.mp4'
AUDIO = '08-audio.mp3'


def decoder_fixtures(d):
    import pymupdf as pdf
    folder=d.parent/('decoder-'+d.name)
    folder.mkdir()
    font=Path(os.environ['LOCALAPPDATA'])/'Microsoft/Windows/Fonts/Vazirmatn-Medium.ttf'
    if not font.is_file():
        font=Path(os.environ['WINDIR'])/'Fonts/tahoma.ttf'
    doc=pdf.open()
    for i,lines in enumerate([['سلام دنیا، این یک پیش‌نمایش فارسی است.', 'می‌خواهم پوشه‌ها را باز کنم.', 'گزارش سال ۱۴۰۵ • نسخهٔ ۲۳'],
                              ['صفحهٔ دوم، متن فارسی و انگلیسی', 'پژوهشگر، چای، کتاب و گلدان', 'شمارهٔ پرونده ۱۲۳۴۵۶۷۸۹۰']]):
        page=doc.new_page(width=600,height=420)
        page.draw_rect((24,26,576,31),fill=(.12,.41,.8) if not i else (.1,.6,.35),color=None)
        page.insert_text((34,75),f'Project overview   /   Page {i+1}',fontname='hebo',fontsize=22)
        for j,line in enumerate(lines):
            rect=(25,110+75*j,570,180+75*j)
            css='@font-face {font-family: fa; src: url('+font.name+');} div {font-family: fa; font-size: 25pt; color:#152e47;}'
            result=page.insert_htmlbox(rect,'<div dir="rtl" lang="fa">'+line+'</div>',css=css,archive=pdf.Archive(str(font.parent)))
            assert result[0]>=0
    doc.save(folder/PDF,garbage=4,deflate=True)
    doc.save(folder/'02-protected.pdf',encryption=pdf.PDF_ENCRYPT_AES_256,user_pw='test',owner_pw='fixture')
    doc.close()
    (folder/'03-corrupt.pdf').write_bytes(b'%PDF-1.6\n1 0 obj << /Type /Catalog /Pages 120 0 R >>\nendobj\ntruncated')
    svg='''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 400">
  <circle cx="190" cy="200" r="120" fill="#4385de"/>
  <circle cx="320" cy="200" r="120" fill="#7752ea" opacity=".8"/>
  <path d="M325 310 L450 82 L575 310 Z" fill="#00b184"/>
  {}
</svg>'''
    (folder/'04-diagram.svg').write_text(svg.format('<text x="60" y="350">Shapes</text>'))
    (folder/'05-path.svg').write_text(svg.format(''))
    (folder/'06-invalid.svg').write_text('<svg><broken')
    movie=ROOT/'docs/media/film.mp4'
    shutil.copyfile(movie,folder/VIDEO)
    (folder/'10-missing.mp4').write_bytes(movie.read_bytes()[:64])
    def ff(*args):
        subprocess.run(['ffmpeg','-nostdin','-v','error','-y',*args],check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    noise='anoisesrc=color=pink:amplitude=0.005:duration=9:seed=73:sample_rate=44100'
    ff('-f','lavfi','-i',noise,'-i',d/IMAGE,'-map','0:a','-map','1:v','-vf','crop=1000:1000,scale=256:256',
       '-c:v','mjpeg','-disposition:v','attached_pic',
       '-id3v2_version','3','-metadata:s:v','comment=Cover (front)',
       '-metadata','title=Morning light','-metadata','artist=Studio 23','-metadata','album=Field recordings',folder/AUDIO)
    ff('-f','lavfi','-i',noise,folder/'09-باغ.flac')
    ff('-i',movie,'-t','5','-an','-vf','scale=640:360','-c:v','libvpx-vp9','-threads','3',
       '-deadline','realtime','-cpu-used','6','-b:v','800k',folder/'11-demo.webm')
    return folder


def helpers(a):
    import psutil
    return [p for p in psutil.Process(a.proc.pid).children() if p.cmdline()[1:2]==['--preview-helper']]


def helper(a):
    children=helpers(a)
    assert len(children)==1,children
    return children[0]


def capture_sizes(a,label):
    p=a.capture(label)['preview']
    a.size(360,280)
    compact=a.capture('narrow-'+label)['preview']
    if p['error']:
        for button in ['cta','retry'] if p['error']=='crash' else ['cta']:
            _,y,w,h=compact[button]
            assert w and y>=46 and y+h<=234,compact
    elif p['duration']:
        assert not compact['volume_bar'][2] and compact['scrub'][2]>=120,compact
        assert compact['content'][1]+compact['content'][3]<=compact['scrub'][1],compact
    a.size(1080,720)
    return p


def documents(folder,theme):
    a=App('docs-'+theme,folder,theme=theme)
    try:
        a.size(1080,720)
        a.cell(0)
        assert not helpers(a)
        a.key(SPACE)
        p=a.ready(PDF,'pdf')
        assert p['page']==1 and p['pages']==2 and p['frame'],p
        child=helper(a)
        capture_sizes(a,'persian-pdf')
        a.key(34)
        a.until('PageDown',lambda:a.pv()['page']==2)
        assert a.pv()['cached']
        a.capture('second-page')
        a.msg(0x20a,120<<16)
        a.until('plain wheel',lambda:a.pv()['page']==1)
        for key,page in [(DOWN,2),(38,1),(35,2),(36,1)]:
            a.key(key)
            assert a.pv()['page']==page
        a.msg(0x200,0,a.point(540,350))
        frame=a.pv()['frame']
        a.msg(0x20a,120<<16|8)
        a.until('Ctrl+wheel crop',lambda:a.pv()['frame']>frame and a.pv()['zoom']==1.25)
        a.key(0xbb)
        a.msg(0x201,1,a.point(540,350))
        time.sleep(.06)
        a.msg(0x200,1,a.point(680,250))
        time.sleep(.14)
        a.msg(0x202,0,a.point(680,250))
        assert a.pv()['pan'][0]>0
        a.capture('pdf-crop')
        a.key(48)
        assert not a.pv()['zoom']
        assert helper(a)==child
        child.kill()
        a.until('recovery',lambda:a.pv()['error']=='crash')
        capture_sizes(a,'recovery')
        a.click(*mid(a.pv()['retry']))
        a.until('Retry',lambda:a.pv()['frame'] and not a.pv()['error'])
        assert helper(a)!=child
        assert a.step('02-protected.pdf','pdf')['error']=='locked'
        capture_sizes(a,'password')
        assert a.step('03-corrupt.pdf','pdf')['error']=='pdf'
        capture_sizes(a,'corrupt')
        p=a.step('04-diagram.svg','svg')
        assert p['omitted'] and p['alpha'] and not p['source'],p
        capture_sizes(a,'svg')
        a.key(ord('V'))
        p=a.ready()
        assert p['source'] and p['lines']>=5,p
        capture_sizes(a,'source')
        x,y,w,h=a.pv()['toggle']
        a.click(x+w/4,y+h/2)
        a.until('toggle preview',lambda:not a.pv()['source'])
        a.key(0xbb)
        assert a.pv()['zoom']>1
        p=a.step('05-path.svg','svg')
        assert not p['omitted'] and not p['source'] and p['frame']
        a.capture('svg-path')
        p=a.step('06-invalid.svg','svg')
        assert p['source'] and p['svg_failed'],p
        a.capture('svg-invalid')
        a.key(ESC)
        assert not helpers(a)
    finally:
        a.close()


def playback(folder,theme):
    a=App('media-'+theme,folder,theme=theme)
    try:
        a.size(1080,720)
        a.cell(a.state()['names'].index(VIDEO))
        time.sleep(.8)
        a.key(SPACE)
        p=a.ready(VIDEO,'video')
        assert p['duration']>30 and not p['paused'] and p['frame'],p
        paints=[s for _,i,_,s in a.presented() if i==p['index']]
        print('Video first paint',paints[0],'first frame ms',p['decode_ms'],flush=True)
        a.until('autoplay',lambda:a.pv()['position']>.3 and a.pv()['frame']>3)
        child=helper(a)
        a.key(SPACE)
        p=a.pv()
        assert p['paused'] and p['open']
        # A mixed grid behind the player can still have pending Shell thumbnails.
        a.idle()
        t=p['position']
        for key,mods,delta in [(76,(),5),(74,(),-5),(RIGHT,(16,),5),(LEFT,(16,),-5)]:
            a.key(key,mods)
            t+=delta
            a.until('seek '+str(key),lambda:abs(a.pv()['position']-t)<.3)
            assert a.pv()['paused'] and a.pv()['name']==VIDEO
        a.key(36)
        a.until('Home',lambda:a.pv()['position']<.1)
        a.key(ord('M'))
        assert a.pv()['muted']
        a.key(38)
        assert not a.pv()['muted']
        a.key(DOWN)
        assert a.pv()['volume']==.9
        a.click(*mid(p['volume_bar']))
        assert .45<a.pv()['volume']<.55
        x,y,w,h=p['scrub']
        a.msg(0x201,1,a.point(x+24,y+h/2))
        time.sleep(.1)
        a.msg(0x200,1,a.point(x+w*.52,y+h/2))
        time.sleep(.3)
        a.msg(0x202,0,a.point(x+w*.52,y+h/2))
        a.until('scrub dark scene',lambda:21<a.pv()['position']<22)
        capture_sizes(a,'video')
        a.click(*mid(a.pv()['content']))
        assert not a.pv()['paused']
        a.key(ord('K'))
        assert a.pv()['paused']
        a.click(*mid(a.pv()['mute']))
        assert a.pv()['muted']
        p=a.step(AUDIO,'audio')
        assert helper(a)==child and p['muted'] and .45<p['volume']<.55
        assert p['title']=='Morning light' and not p['paused'],p
        a.until('audio clock',lambda:a.pv()['position']>.3)
        a.click(*mid(a.pv()['play']))
        assert a.pv()['paused']
        a.msg(0x200,0,a.point(490,300))
        capture_sizes(a,'audio')
        p=a.step('09-باغ.flac','audio')
        assert p['duration']>8 and not p['title']
        a.capture('audio-tile')
        assert a.step('10-missing.mp4','video')['error']=='unsupported'
        capture_sizes(a,'codec')
        p=a.step('11-demo.webm','video')
        assert p['width']==640 and p['frame'] and not p['error']
        a.until('WebM progress',lambda:a.pv()['position']>.2)
        a.msg(0x112,0xf020)
        time.sleep(.8)
        assert a.is_minimized()
        frames=Path(str(a.base)+'.frames')
        size=frames.stat().st_size
        time.sleep(2)
        assert frames.stat().st_size==size
        a.msg(0x112,0xf120)
        time.sleep(.4)
        t=a.pv()['position']
        a.until('resume',lambda:a.pv()['position']>t+.2)
        a.until('ended',lambda:a.pv()['ended'],7)
        assert a.pv()['paused']
        a.idle()
        a.key(SPACE)
        a.until('restart',lambda:0<a.pv()['position']<2 and not a.pv()['paused'])
        a.click(80,60)
        assert not a.pv()['open'] and not helpers(a)
    finally:
        a.close()


def helper_files(folder):
    for name in (PDF,VIDEO):
        path=folder.parent/('delete-'+Path(name).suffix[1:]+folder.name)
        path.mkdir()
        target=path/('b'+Path(name).suffix)
        shutil.copyfile(folder/name,target)
        (path/'a.txt').touch()
        (path/'c.txt').touch()
        a=App('release-'+target.suffix[1:],path)
        try:
            a.cell(1)
            a.key(SPACE)
            assert a.ready(target.name)['frame']
            a.key(46)
            a.until('advance',lambda:a.pv()['name']=='c.txt' and not target.exists())
            a.until('toast',lambda:a.state()['toast_rect'][2]>0)
            a.key(90,CTRL)
            a.until('restore',lambda:target.exists() and a.state()['count']==3)
            a.key(LEFT)
            assert a.ready(target.name)['frame']
            moved=target.with_name('z'+target.suffix)
            target.rename(moved)
            a.until('rename',lambda:a.pv()['name']=='c.txt')
            a.key(RIGHT)
            assert a.ready(moved.name)['frame']
            moved.unlink()
            a.until('external delete',lambda:a.pv()['name']=='c.txt')
            shutil.copyfile(folder/name,target)
            a.until('listing',lambda:a.state()['count']==3)
            a.key(LEFT)
            assert a.ready(target.name)['frame']
            child=helper(a)
            volume=(C.c_ulong*5)(20,2,0,1 << (ord(path.drive[0].upper())-65),0)
            a.msg(0x219,0x8001,C.addressof(volume))
            assert not a.pv()['open'] and not child.is_running()
            print('Delete, Undo, external rename/delete and device query passed',name,flush=True)
        finally:
            a.close()


def decoder_idle(folder):
    for name in (PDF,VIDEO):
        path=folder.parent/('idle-'+Path(name).suffix[1:]+folder.name)
        path.mkdir()
        shutil.copyfile(folder/name,path/name)
        a=App('idle-'+Path(name).suffix[1:],path)
        try:
            a.size(1080,720)
            time.sleep(.6)
            cold=memory(a.proc)[0]
            # Establish the working set of the ordinary interactive grid first.
            # Even without Preview the renderer faults in pages over its first
            # few dozen frames. Send client messages only on this private desktop.
            for x in range(100,820,5):
                a.msg(0x200,0,a.point(x,98))
                time.sleep(.018)
            a.cell(0)
            a.msg(0x200,0,a.point(490,300))
            time.sleep(.6)
            before=memory(a.proc)[0]
            a.msg(0x100,SPACE,1)
            worst=0
            start=time.monotonic()
            while time.monotonic()-start<.6:
                worst=max(worst,a.msg(0))
                time.sleep(.006)
            a.msg(0x101,SPACE,0xc0000001)
            p=a.ready(name)
            assert p['frame'] and not p['error'] and worst<.05,(p,worst)
            child=helper(a)
            if name==VIDEO:
                a.until('playing',lambda:a.pv()['position']>.3)
                a.key(SPACE)
                assert a.pv()['paused']
            live=memory(a.proc)[0]
            a.idle()
            if name==VIDEO:
                pos=a.pv()['position']
                a.key(SPACE)
                a.until('resume before close',lambda:a.pv()['position']>pos+.15)
            close=time.monotonic()
            start=qpc()
            a.msg(0x100,ESC,1)
            child.wait(timeout=.5)
            print('Escape to helper exit ms',round(1000*(time.monotonic()-close),2),flush=True)
            a.until('helper survived close',lambda:not child.is_running())
            a.msg(0x101,ESC,0xc0000001)
            assert not a.pv()['open'] and not helpers(a)
            time.sleep(.6)
            if name==VIDEO:
                log=Path(str(a.base)+'.frames').read_text().splitlines()
                muted=next(int(s[2:]) for s in log if s.startswith('Q '))
                delay=(muted-start)*1000/qpf()
                print('Escape to Media Engine mute acknowledgement ms',round(delay,3),flush=True)
                assert 0<delay<30
            after=memory(a.proc)[0]
            print(name,'max WM_NULL ms',round(1000*worst,3),'GUI MiB cold',cold,'grid',before,
                  'active delta',live-before,'retained',after-before,'surviving helpers',len(helpers(a)),flush=True)
            assert (after-before)*1048576<=5_000_000
        finally:
            a.close()


def helper_failure(folder):
    from unittest.mock import patch
    path=folder.parent/('failure-'+folder.name)
    path.mkdir()
    shutil.copyfile(folder/PDF,path/PDF)
    source=folder.parent/('job-'+folder.name+'.bin')
    with source.open('wb') as f:
        f.write(b'copy in progress')
        f.truncate(32*1024*1024)
    with patch.dict(os.environ,DFM_TEST_COPY_DELAY_MS='400'):
        a=App('helper-failure',path)
    try:
        xy=dnd.bg_xy(a)
        assert dnd.enter(a,*xy,[source],allowed=dnd.COPY)['effect']==dnd.COPY
        dnd.drop(a,*xy,allowed=dnd.COPY)
        a.until('copy never started',lambda:a.state()['jobs'])
        a.cell(a.state()['names'].index(PDF))
        a.key(SPACE)
        assert a.ready(PDF)['frame'] and a.state()['jobs']
        child=helper(a)
        child.kill()
        a.until('helper crash during copy',lambda:a.pv()['error']=='crash')
        assert a.state()['jobs']
        a.click(*mid(a.pv()['retry']))
        a.until('recovery during copy',lambda:a.pv()['frame'] and not a.pv()['error'])
        a.until('copy after crash',lambda:not a.state()['jobs'],30)
        assert (path/source.name).read_bytes()==source.read_bytes()
        print('Copy completed after decoder crash and Retry',flush=True)
        child=helper(a)
        child.suspend()
        a.key(34)
        a.until('stuck decoder',lambda:a.pv()['error']=='crash',12)
        assert not child.is_running()
        a.key(13)
        assert not a.pv()['open'] and PDF in Path(str(a.base)+'.opened').read_text(encoding='utf-8')
        print('Stalled decoder timed out, Enter dispatched default app',flush=True)
    finally:
        a.close()


def inside():
    assert base.desktop(base.K.GetCurrentThreadId()).startswith('correct-hidden-')
    base.init_idle_text_services()
    d=fixtures()
    import traceback
    failed=[]
    for check in [formats, animation, image_controls, routing, covered_drop, delete_restore, places, watch, edge_formats, text_memory, minimize]:
        try:
            check(d)
            print('PASS',check.__name__,flush=True)
        except Exception:
            failed.append(check.__name__)
            traceback.print_exc()
    for theme in ['dark','light']:
        visuals(d,theme)
        trash(d,theme)
        compact_cards(d,theme)
    folder=decoder_fixtures(d)
    for theme in ['dark','light']:
        documents(folder,theme)
        playback(folder,theme)
        trash(folder,theme,'pdf')
        print('PASS documents, playback, Trash PDF',theme,flush=True)
    helper_files(folder)
    helper_failure(folder)
    decoder_idle(folder)
    print('PASS helper files and idle',flush=True)
    assert not failed,failed


def main():
    for path in (CAP,WORK/'tmp',WORK/'appdata'):
        path.mkdir(parents=True,exist_ok=True)
    os.environ.update(TEMP=str(WORK/'tmp'),TMP=str(WORK/'tmp'),APPDATA=str(WORK/'appdata'))
    if '--inside' in sys.argv:
        return inside()
    sys.path.insert(0,str(Path.home()/'.agents.retired-2026-12-18/source/correct'))
    import hidden
    guard=Path.home()/'.dio-kit/personal/tools/gaming.py'
    subprocess.run([sys.executable,guard,'check'],check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    with (WORK/'preview.log').open('wb') as out,(WORK/'preview.err').open('wb') as err:
        proc=hidden.popen([sys.executable,'-B',Path(__file__).resolve(),'--inside'],str(ROOT),dict(os.environ),b'',out,err)
        try:
            return proc.wait(timeout=600)
        finally:
            proc.close()


if __name__=='__main__':
    raise SystemExit(main())
