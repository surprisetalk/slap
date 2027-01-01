#!/usr/bin/env python3
"""Compares examples/lib/lil.slap and examples/lib/deck.slap with lilt, Decker's own Lil in C, output for output.
Not part of make test, since it needs Decker's source.

    python3 tests/decker-refs.py path/to/decker [programs] [seed]

It builds lilt in a scratch directory. Then it runs on both: Decker's tests, and random programs, each of which shows some
values. What a test does with an image, a sound, an array or rich text is left out, since those come with the decks.
Then both read and write decks: each one in Decker's source, and as many random ones as programs, which are made up or are one of Decker's with pieces
of it changed.
Last it uses each deck in Decker's source: Decker itself, with no window, and tests/decker-play.slap get the same clicks, drags, keys and texts, and each picture and each sample
of sound must be the same. So it does with random dialogs, and with random decks of odd widgets and scripts. Then decker-sdl.slap shows a deck in a window without a screen."""

import base64, concurrent.futures, json, os, random, re, shutil, struct, subprocess, sys, tempfile, time

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
if len(sys.argv) < 2 or not os.path.isfile(sys.argv[1] + "/c/lilt.c"):
    sys.exit("decker-refs: expected the path of Decker's source folder, with a c/lilt.c in it, got " + repr(sys.argv[1:2]))
PROGRAMS = int(sys.argv[2]) if len(sys.argv) > 2 else 300
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 1
NEEDS_DECKS = {"rtext.lil": "rtext and image"}  # whole tests of an interface that lil.slap does not have
NEEDS_DECKS_PART = re.compile(r"\b(image|sound|array)\[|\brtext\.|\b(img|snd)\[|%%IMG")
bad = lost = refused = 0


def run(argv, cwd, stdin):
    start = time.monotonic()
    with open(stdin) as f:
        r = subprocess.run(argv, stdin=f, capture_output=True, timeout=20, cwd=cwd)
    return r.stdout, r.stderr, r.returncode, time.monotonic() - start


def compare(name, path, cwd, build="slap"):
    """Runs a program on both, and gives the seconds that each took. lilt ends with 0 when a program does not parse, and slap with 1, after the same message."""
    global bad, lost
    want, why, want_code, c_seconds = run([LILT, path], cwd, os.devnull)
    if want_code < 0 or b"<NULL>" in want:  # lilt read past its memory, so it says nothing
        lost += 1
        return c_seconds, 0
    got, error, code, seconds = run([os.path.abspath(build), path], cwd, "examples/lil-run.slap")
    if got != want or why.strip() not in error or bool(why or want_code) != bool(code):
        bad += 1
        a, b = want.decode("latin-1").split("\n"), got.decode("latin-1").split("\n")
        at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        print(f"{name}: differs from line {at + 1} on\n  C    {a[at:at + 2]} {why.decode().strip()[:200]}\n  slap {b[at:at + 2]} {error.decode().strip()[:300]}")
    return c_seconds, seconds

# Stands in for Decker's io_sdl2.h: events come from stdin, and pictures and sounds go to files
SHIM = r"""/* stands in for io_sdl2.h: no window, no sound. Events come from stdin, and frames go to a file */
typedef unsigned int Uint32; typedef unsigned char Uint8; typedef short Sint16;
enum { KEY_UP=1073741906, KEY_DOWN=1073741905, KEY_LEFT=1073741904, KEY_RIGHT=1073741903, KEY_PAGEUP=1073741899, KEY_PAGEDOWN=1073741902, KEY_HOME=1073741898, KEY_END=1073741901,
 KEY_SPACE=32, KEY_BACKSPACE=8, KEY_DELETE=127, KEY_ESCAPE=27, KEY_RETURN=13, KEY_TAB=9, KEY_CAPSLOCK=1073741881, KEY_LSHIFT=1073742049, KEY_RSHIFT=1073742053, KEY_LCTRL=1073742048, KEY_RCTRL=1073742052,
 KEY_LGUI=1073742051, KEY_RGUI=1073742055, KEY_LEFTBRACKET='[', KEY_RIGHTBRACKET=']', KEY_0='0', KEY_1='1', KEY_2='2', KEY_3='3', KEY_9='9', KEY_l='l', KEY_j='j', KEY_k='k', KEY_m='m', KEY_r='r', KEY_t='t',
 KEY_u='u', KEY_y='y', KEY_F1=1073741882, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEYPAD_UP=1073741920, KEYPAD_DOWN=1073741914, KEYPAD_LEFT=1073741916,
 KEYPAD_RIGHT=1073741918, KEYPAD_OK=1073741913, KEYPAD_CANCEL=1073741915 };
enum { KEYM_LSHIFT=1, KEYM_RSHIFT=2, KEYM_LCTRL=64, KEYM_RCTRL=128, KEYM_LALT=256, KEYM_RALT=512, KEYM_LGUI=1024, KEYM_RGUI=2048 };
void interpreter_lock(void){} void interpreter_unlock(void){}
void base_path(char*p){p[0]=0;} void open_url(char*x){(void)x;}
lv*clip_=NULL; lv*get_clip(void){return lmistr("");} void set_clip(lv*x){(void)x;}
int nosound=0; void sfx_pump(void*user,Uint8*b,int n);FILE*pcm_; lv*readwav(char*n,int r){(void)n,(void)r;return sound_make(lms(0));}
int record_possible(void){return 0;} int record_begin(void){return 0;} void record_pause(int d){(void)d;} void record_finish(int d){(void)d;}
void event_quit(void);void event_touch(void);void event_key(int c,int m,int down,const char*name);void event_scroll(pair s);void event_pointer_move(pair raw,pair scaled);
void event_pointer_button(int primary,int middle,int down);void event_file(char*p);void field_input(char*text);void event_padbutton(int b,int down);void event_padaxes(int x,int y);
void script_go(char*name);
int dump_=0; FILE*out_; pair wsize_={0,0};
void write_frame(int frame,char*pal,lv*buffer){
	pair size=buff_size(buffer);int h[2]={size.x,size.y};fwrite(h,4,2,out_);
	for(int y=0;y<size.y;y++)for(int x=0;x<size.x;x++){int pix=0xFF&buffer->sv[x+y*size.x];if(!pix)pix=32;pix=anim_pattern(pal,pix,frame);fputc(get_color(pal,pix,frame,x,y),out_);}fflush(out_);
}
void process_events(pair disp,pair size,int scale){
	(void)disp,(void)size,(void)scale; static char l[4096]; static int wait=0,mods=0; int x,y;
	if(wait>0){wait--;return;}
	while(1){
		if(!fgets(l,sizeof l,stdin)){fclose(out_);exit(0);}
		l[strcspn(l,"\n")]=0;
		if(sscanf(l,"tick %d",&x)==1){wait=x-1;return;}
		if(!strcmp(l,"dump")){dump_=1;return;}
		if(sscanf(l,"move %d %d",&x,&y)==2)event_pointer_move((pair){x,y},(pair){x,y});
		else if(!strcmp(l,"down"))event_pointer_button(1,0,1); else if(!strcmp(l,"up"))event_pointer_button(1,0,0);
		else if(sscanf(l,"keydown %d",&x)==1){char n[2]={x<128?x:0,0};if(x==KEY_LSHIFT)mods|=1;if(x==KEY_LCTRL)mods|=64;event_key(x,mods,1,n);}
		else if(sscanf(l,"keyup %d",&x)==1){char n[2]={x<128?x:0,0};if(x==KEY_LSHIFT)mods&=~1;if(x==KEY_LCTRL)mods&=~64;event_key(x,mods,0,n);}
		else if(!strncmp(l,"text ",5))field_input(lmutf8(l+5)->sv);
		else if(!strncmp(l,"go ",3))script_go(l+3);
		else {fprintf(stderr,"decker-ref: no such event: %s\n",l);exit(2);}
	}
}
lv*readimage(char*p,int g){(void)p,(void)g;return image_empty();}
int framebuffer_flip(pair disp,pair size,int scale,int background,int frame,char*pal,lv*buffer){
	(void)disp,(void)scale;
	if(dump_){dump_=0;write_frame(frame,pal,buffer);}
	{Sint16 b[134];int n=frame_count%3==2?134:133;sfx_pump(NULL,(Uint8*)b,2*n);fwrite(&frame_count,4,1,pcm_);fwrite(b,2,n,pcm_);}
	frame_count++;return 1;
}
void toolbar_flip(lv*b,int f,char*p,rect d){(void)b,(void)f,(void)p,(void)d;} void finish_flip(void){}
pair get_display_size(void){return (pair){100,100};} int get_display_density(pair d){(void)d;return 1;}
void window_set_title(char*x){(void)x;} void window_set_opacity(float x){(void)x;} void window_set_cursor(int x){(void)x;} void window_set_fullscreen(int f){(void)f;}
pair window_get_size(void){return wsize_;} void window_set_size(pair w,pair size,int scale){(void)w,(void)scale;wsize_=size;}
void tick(lv*env); void sync(void); void io_init(void){} void io_run(lv*env){(void)env;}
"""
MAIN = r"""
void script_go(char*name){n_go(deck,l_list(lmcstr(name)));}
int main(int argc,char**argv){
	char*a[]={argv[0],argv[1],NULL};out_=fopen(argv[2],"wb");char pn[4096];snprintf(pn,sizeof pn,"%s.pcm",argv[2]);pcm_=fopen(pn,"wb");windowed=1;decker_main(2,a);(void)argc;
	iwrite(deck,lmistr("locked"),ONE);resize_window(deck);
	while(!should_exit&&lb(ifield(deck,"locked"))&&ms.type!=modal_url&&ms.type!=modal_open&&ms.type!=modal_save){tick(env);sync();}fclose(out_);fclose(pcm_);return 0;
}
"""
# These show the time, so nothing holds still to compare. They get no clicks
ALONE = {"tour", "zazz"}
KEYS = [1073741903, 1073741904, 1073741905, 1073741906, 13, 9, 32, 8, 127, 1073741898, 1073741901, 1073741899, 1073741902, 27]


def player(source, d):
    """Decker without a window. It stops where it asks for a file, where it asks to open a link out of the deck, and where a deck unlocks itself and gets menus: decker.slap has none
    of these, so what comes after has nothing to be compared with. NOTE: No multiplication is fused with an addition, since slap fuses none. Alternative: clang's default on an ARM. Then the ends of some clipped lines
    differ by a pixel, and so they do between Decker on an ARM and on an x86."""
    shutil.copytree(source, d)
    with open(d + "/c/decker.c") as f:
        c = f.read()
    at = c.index("#include <SDL_version.h>")
    c = c[:at] + '#include "io_shim.h"' + c[c.index("#endif", at) + 6:]
    c = c.replace("int main(int argc,char**argv){", "int decker_main(int argc,char**argv){") + MAIN
    for theirs, ours in (
        ("ret(ms.verb->lv[ms.grid.row])", "ret(ms.grid.row<0?LNIL:ms.verb->lv[ms.grid.row])"),  # with no row picked C reads what lies before the list, and that differs from run to run
        ("seed=0xFFFFFFFF&now;", "(void)now;"),  # the clock. Without it the seed is lil.h's, and what the modules drew as the deck was read counts, as in decker.slap
    ):
        if c.count(theirs) != 1:
            sys.exit(f"decker-refs: expected one {theirs} in decker.c, found {c.count(theirs)}")
        c = c.replace(theirs, ours)
    for name, text in (("decker.c", c), ("io_shim.h", SHIM)):
        with open(f"{d}/c/{name}", "w") as f:
            f.write(text)
    for argv in (["make", "c/resources.h"], ["cc", "-O1", "-w", "-ffp-contract=off", '-DVERSION="1.73"', "-o", "player", "c/decker.c", "-lm"]):
        made = subprocess.run(argv, cwd=d, capture_output=True, timeout=300)
        if made.returncode:
            sys.exit(f"decker-refs: {argv[0]} failed: " + made.stderr.decode("latin-1")[-2000:])
    return d + "/player"


def events(rng):
    lines = ["tick 2", "dump"]
    for _ in range(12):
        x, y = rng.randrange(5, 508), rng.randrange(5, 338)
        lines += [f"move {x} {y}", "tick 1", "down", "tick 1"]
        if rng.randrange(3) == 0:
            lines += [f"move {x + rng.randrange(-40, 40)} {y + rng.randrange(-40, 40)}", "tick 1"]
        lines += ["up", "tick 2"] + (["down", "tick 1", "up", "tick 2"] if rng.randrange(4) == 0 else [])
        for _ in range(3):
            key = rng.choice(KEYS)
            lines += [f"keydown {key}", "tick 1", f"keyup {key}", "tick 2"]
        if rng.randrange(2):
            lines += [f"text ab c{rng.randrange(9)}", "tick 1"]
        lines += ["dump", f"tick {rng.choice([1, 5, 35])}"]
    return lines + ["dump"]


def asking(rng):
    """A deck whose button opens some dialogs, and what the user does in them"""
    texts = ['"What?"', '"two\\nlines"', "rtext.make[\"big\" \"menu\"]", '("one","two","three")', '""', "12", "image[(9,9)]"]
    calls = []
    for _ in range(4):
        kind, last = rng.choice([("none", []), ("bool", ['"Yes"', "3"]), ("string", ['"abc"', '""', 'rtext.make["x" "mono"]', "4"]), ("choose", ['("one","two")', '("a","b") dict 1,2', "range 12", '"x"', "()"])])
        more = [f'"{kind}"'] + ([rng.choice(last)] if last and rng.randrange(4) else [])
        if kind == "choose" and len(more) == 2 and rng.randrange(2):
            more.append(rng.choice(['"two"', "2", '"none"']))
        calls.append(f"f.text:\"%s<%j>\" format f.text,list alert[{' '.join([rng.choice(texts)] + more)}]")
    deck = '{deck}\nversion:1\ncard:0\nsize:[%d,%d]\n\n{card:home}\n{widgets}\nb:{"type":"button","size":[60,20],"pos":[4,4],"script":"home.0","text":"Go"}\n' \
        'f:{"type":"field","size":[290,40],"pos":[4,196]}\n\n{script:home.0}\non click do\n' + "\n".join(calls) + "\nend\n{end}\n"
    deck = deck.replace("[%d,%d]", rng.choice(["[300,240]", "[300,240]", "[120,80]", "[210,100]"]))
    lines = ["tick 2", "move 20 10", "down", "tick 1", "up", "tick 3", "dump"]
    for _ in range(12):
        x, y = rng.randrange(45, 255), rng.randrange(60, 200)
        lines += rng.choice([[f"move {x} {y}", "tick 1", "down", "tick 1", "up", "tick 2"], [f"text a{rng.randrange(9)}"], ["keydown 27", "tick 1", "keyup 27"]] + [[f"keydown {k}", "tick 1", f"keyup {k}"] for k in rng.sample(KEYS, 3)])
        lines += ["tick 2", "dump"]
    return deck, lines


def box(rng):
    return {"size": rng.choice([[0, 0], [1, 1], [5, 3], [15, 15], [16, 40], [40, 16], [60, 20], [100, 60], [17, 51], [31, 12], [-5, 10], [90, 5], [120, 50], [120, 51]]), "pos": [rng.randrange(-10, 380), rng.randrange(-10, 280)]}


def odd(rng, kind):
    """A widget with a size, a look and a value that few decks have"""
    o = {"type": kind, **box(rng), "show": rng.choice(["solid", "solid", "solid", "invert", "transparent", "none"]), "locked": rng.randrange(4) == 0}
    if rng.randrange(3) == 0:
        o["font"] = rng.choice(["body", "menu", "mono", "nofont"])
    if rng.randrange(3) == 0:
        o["pattern"] = rng.choice([0, 1, 2, 9, 13, 19, 27, 28, 31, 32, 33, 40, 47])
    if kind == "button":
        o.update(text=rng.choice(["", "A", "A long label that does not fit", "two\nlines"]), style=rng.choice(["round", "rect", "check", "invisible"]), value=rng.randrange(2), shortcut=rng.choice(["", "a", "b"]))
    if kind == "slider":
        o.update(style=rng.choice(["horiz", "vert", "bar", "compact"]), interval=rng.choice([[0, 10], [5, 5], [10, 0], [-3.5, 1e9], [0, 1]]), step=rng.choice([1, 0.1, 7, 0, -1]), value=rng.choice([0, 3, 1e6, -9]), format=rng.choice(["%f", "%i items", "%0.2f", ""]))
    if kind == "canvas":
        o.update(border=rng.randrange(2), scale=rng.choice([1, 2, 0.5, 3.7]), draggable=rng.randrange(2), image=rng.choice(["%%IMG0AAQABPDwkPA=", "%%IMG0AAgAAv8A"]))
    if kind == "field":
        o.update(style=rng.choice(["rich", "plain", "code"]), align=rng.choice(["left", "center", "right"]), border=rng.randrange(2), scrollbar=rng.randrange(2), scroll=rng.choice([0, 5, 9999]))
        o["value"] = rng.choice(["", "x", "one two three four five six seven eight nine ten " * 3, "a\n\nb\n", {"text": ["plain ", "link", " tail"], "font": ["", "menu", "mono"], "arg": ["", "nxt", ""], "pat": [1, 1, 37]}])
    if kind == "grid":
        o.update(size=rng.choice([o["size"], [150, 70], [110, 90]]), headers=rng.randrange(2), lines=rng.randrange(2), scrollbar=rng.randrange(2), bycell=rng.randrange(2), row=rng.choice([-1, 0, 1, 50]), col=rng.choice([-1, 0, 1]), scroll=rng.choice([0, 1, 99]),
                 widths=rng.choice([[], [20], [0, 30], [30, 20], [500]]), format=rng.choice(["", "si", "Bbt", "ILc", "fhH"]))
        o["value"] = rng.choice([{}, {"a": [1, 2, 3, 4, 5, 6, 7, 8]}, {"a": ["x", "y"], "b": [1, 2], "c": [0, 1]}, {"name": ["p", "q", "r"], "_bg": [0, 12, 33], "_fg": [1, 35, 0], "b": [4, 5, 6]}, {"a": [1, 2, 3], "_hideby": [0, 1, 0], "b": ["u", "v", "w"]}])
    return o


# What a script does, with L for the word that shows a value. N is a small number, K and W name widgets
ACTS = ["L[W.K]", "L[W.K]", "W.K2:V", "L[deck.K]", "L[deck.add[V]]", "L[deck.remove[V]]", "L[card.add[V]]", "L[card.remove[V]]", "L[gamepad.K]", "L[rtext.index[\"abc\" V]]", "L[deck.version]",
        'a:array[8 "u8"] a[N]:5 L[a.slice[(N,9)].size] L[a[(N-4,9)]] L[a.copy[(N,7)][(0,9)]]', 'a:array["hello"] L[a.size]', 'alert["over\nit" TYPE]', 'L[alert["What?" TYPE]]',
        "q:N on h x do q:q+1 x*q end G.value:insert k with h end", "q:N on h x do q:q+1 x*q end G.value:insert k with list ((list h) dict (list 7)) end", 'G.value:insert k with eval["n:N on h x do n:n+1 x*n end h"].value end',
        "L[G.value.k[0][4]] L[(first keys G.value.k[0])[4]]", "on h x do N+x end e:eval[\"h[x]\" (\"h\",\"x\") dict (list h),4] sleep[N] L[e.value]", "on h x do L[x] x+N end sleep[N] L[h[h[1]]]",
        "j:0 while j<N j:j+1 sleep[1] end L[j]", "each x in range 3000 y:x end L[y]", "card.event[\"click\"]", 'go["nxt" "SlideLeft" N]', 'go["nxt"]', "i:C.copy[] i.invert[] C.paste[i] L[i.size]", "C.line[(N,N) (30,20)]", "C.pattern:V C.rect[(N,N) (20,20)] C.outline[N]",
        'brush[on br dx dy frame p do image[2,2].map[0 dict 1] end] C.brush:"br" C.line[(1,1) (20,9)]', "deck.remove[card]", "W.toggle[\"solid\" N%2]",
        'L[card.add[TYPED].name]', 'x:card.add[TYPED "C"] L[x.name] x.name:"f" L[x.name] x.name:"" L[x.name]', "L[card.add[W].name]", "L[(first card.paste[card.copy[W]]).name]", 'L[deck.add["card"].name]', 'L[deck.add["card" "nxt"].name]', 'L[deck.add["card" ""].name]',
        "x:W card.remove[x] y:card.add[x] L[y.name,y.type] L[y.size]", 'a:array[16 "u8"] b:a.slice[(N,8)] c:b.slice[(N,4)] b[1]:5 c[0]:N L[a[(0,16)]] b.size:N L[b.size] a.size:N L[b[(0,8)]] c[1]:7 L[a[(0,16)]]',
        "C.scale:V C.lsize:(N,2*N) L[C.size] L[C.lsize]", "W.scale:N W.lsize:V L[W.size]", "L[image[(0,N)].size] L[image[((N-1),N)].size] L[C.copy[(0,0) ((N-1),3)].size] i:image[3,3] i.size:(N-3),5 L[i.size]", "s:sound[each v in range 2000 v%90 end] play[s] sleep[N] s[each v in range 99 9*v end]:N s[1500]:99 sleep[N] s.map[N dict 50] play[s]",
        's:sound[each v in range 200*N v%70 end] play[s "loop"] sleep[N] s[N]:9 play[s "loop"] sleep[9] play[0 "loop"]', "a:image[N,N] b:array[9] sleep[N] L[a.size,b.size]"]
READS = ["name", "locked", "animated", "volatile", "show", "pos", "size", "index", "draggable", "offset", "text", "style", "align", "border", "scrollbar", "scroll", "value", "pattern", "interval", "step", "format", "scale", "widths", "row", "col", "lsize", "data", "images", "cell", "cellvalue", "rowvalue", "shortcut", "headers", "lines", "bycell", "brush", "font", "script", "zork", "a", "x"]
VALUES = ["nil", "3", "47.9", "-1", '"abc"', '"card"', '"sound"', "()", "(2,30)", '"invert"', "deck.sounds.nosuch", "list 1"]


def busy(rng):
    """A deck of odd widgets on top of each other, with buttons whose scripts do what few decks do, and what the user does to it: clicks, and double clicks on cells"""
    kinds = ["button", "slider", "canvas", "field", "field", "grid", "grid"]
    made = {f"w{i}": odd(rng, rng.choice(kinds)) for i in range(7)}
    made |= {"G": {"type": "grid", "size": [110, 60], "pos": [280, 40], "value": {"a": [3, 1, 2], "b": ["x", "yy", "z"]}, "bycell": rng.randrange(2), "widths": rng.choice([[], [30], [0, 30]])}, "C": {"type": "canvas", "size": [60, 40], "pos": [215, 40]}}
    scripts = ""
    for i in range(5):
        acts = []
        for act in rng.choices(ACTS, k=3):
            act = re.sub(r"\bW\b", lambda m: rng.choice(sorted(made)), act)
            act = re.sub(r"\bK2\b", lambda m: rng.choice([k for k in READS if k not in ("name", "index")]), act)
            act = re.sub(r"\bK\b", lambda m: rng.choice(READS), act)
            act = re.sub(r"\bV\b", lambda m: rng.choice(VALUES), act)
            act = act.replace("TYPED", json.dumps(rng.choice(kinds))).replace("TYPE", rng.choice(['"none"', '"bool"', '"string"', '"choose" ("one","two")']))
            acts.append(re.sub(r"\bN\b", lambda m: str(rng.randrange(1, 9)), act))
        made[f"B{i}"] = {"type": "button", "size": [40, 16], "pos": [4 + 42 * i, 2], "text": f"b{i}", "script": f"home.{i}", "shortcut": rng.choice(["", "", "c"])}
        scripts += "{script:home.%d}\non click do\non L x do f.text:(\"%%j\" format list x),\"\\n\",f.text end\n%s\nend\n{end}\n\n" % (i, "\n".join(acts))
    made["f"] = {"type": "field", "size": [200, 180], "pos": [4, 110], "style": "plain"}
    if rng.randrange(3) == 0:
        made["V"] = {"type": "canvas", "size": [30, 20], "pos": [300, 2], "animated": 1, "script": "home.v", "image": "%%IMG0AAgAAv8B"}
        scripts += "{script:home.v}\non view do i:me.copy[] i.translate[(1,0) 1] me.paste[i] end\n{end}\n"
    deck = "{deck}\nversion:1\ncard:0\nsize:[400,300]\n\n{card:home}\n{widgets}\n" + "".join(f"{n}:{json.dumps(o)}\n" for n, o in made.items()) + "\n" + scripts + '\n{card:nxt}\n{widgets}\nf:{"type":"field","size":[60,20],"pos":[90,90]}\n'
    lines = ["tick 2", "dump"]
    for _ in range(14):
        o = made[rng.choice([f"B{i}" for i in range(5)] + sorted(made))]
        x, y = (o["pos"][a] + rng.randrange(-2, max(1, o["size"][a]) + 2) for a in (0, 1))
        lines += [f"move {x} {y}"] + ["tick 1"] * rng.randrange(2) + ["down", "tick 1"]
        if rng.randrange(5) == 0:
            lines += [f"move {x + rng.randrange(-30, 30)} {y + rng.randrange(-30, 30)}", "tick 2"]
        lines += ["up", "tick 1"] + (["down", "tick 1", "up", "tick 1"] if o["type"] == "grid" or rng.randrange(5) == 0 else [])
        for key in rng.choices(KEYS + [97, 98, 99], k=rng.randrange(4)):
            shifted = rng.randrange(5) == 0
            lines += ["keydown 1073742049"] * shifted + [f"keydown {key}"] + ["tick 1"] * rng.randrange(2) + [f"keyup {key}", "tick 1"] + ["keyup 1073742049"] * shifted
        lines += ["text h i"] * rng.randrange(2) + ["tick 1", "dump", f"tick {rng.choice([1, 2, 12])}"]
    return deck, lines + ["dump"]


def picture(data):
    w, h = struct.unpack("<ii", data[:8])
    return w, h, data[8:8 + w * h]


def used(deck, lines, player, d, gap=40):
    """What differs between the two after these events, or nothing, the seconds that slap took, and how Decker ended: at the `end`, with a `stop` before it, or `dead`. Slap goes on where Decker died, and must show the same until then. It is `refused` where slap
    stopped at a second deck, which the head of decker.slap leaves out, and what it showed before that must be the same"""
    for name in os.listdir(d):
        if re.fullmatch(r"slap\d+", name):
            os.remove(f"{d}/{name}")
    with open(d + "/events", "w") as f:
        f.write("\n".join(lines) + "\n")
    with open(d + "/events") as f:
        c = subprocess.run([player, deck, d + "/c"], stdin=f, capture_output=True, timeout=120)
    if c.returncode > 0:
        return f"Decker ended with {c.returncode}: {c.stderr[-200:]!r}", 0, "stop"
    dead = "dead" if c.returncode else ""
    start = time.monotonic()
    with open("tests/decker-play.slap") as f:
        r = subprocess.run(["./slap", deck, d + "/events", d + "/slap", str(gap)], stdin=f, capture_output=True, timeout=120)
    seconds = time.monotonic() - start
    refused = r.returncode == 1 and b"decker: no second deck: this program only uses the one that it opened" in r.stderr
    if r.returncode and not refused:
        return f"slap ended with {r.returncode}: {r.stderr.decode()[-400:]}", seconds, dead or "stop"
    with open(d + "/c", "rb") as f:
        pictures = f.read()
    at = 0
    for i, line in enumerate(lines):
        if line == "dump":
            if at == len(pictures):
                return None, seconds, dead or "stop"
            if refused and not os.path.exists(f"{d}/slap{i}"):
                return None, seconds, "refused"
            want = picture(pictures[at:])
            at += 8 + len(want[2])
            with open(f"{d}/slap{i}", "rb") as f:
                got = picture(f.read())
            if want != got:
                return f"event {i}: {sum(a != b for a, b in zip(want[2], got[2]))} pixels", seconds, dead or "stop"
    if dead or refused:
        return None, seconds, dead or "refused"
    sounds, at, out = {}, 0, r.stdout
    while out[at:at + 4] == b"pcm ":
        end = out.index(b"\n", at)
        turn, n = map(int, out[at + 4:end].split())
        sounds[turn] = b"".join(out[end + 1 + k:end + 3 + k] for k in range(0, n, 4))  # both sides hear the same
        at = end + n + 2
    with open(d + "/c.pcm", "rb") as f:
        pcm = f.read()
    at = 0
    while at + 4 <= len(pcm):
        turn = struct.unpack("<i", pcm[at:at + 4])[0]
        n = 2 * (134 if turn % 3 == 2 else 133)
        if pcm[at + 4:at + 4 + n] != sounds.get(turn, bytes(n)):
            return f"turn {turn} sounds different", seconds, "end"
        at += 4 + n
    return None, seconds, "end"


def window(deck, player, d):
    """The window of decker-sdl.slap, with each rectangle printed: after a resize and a click it must show what Decker does, twice as large and in greys"""
    sys.path.insert(0, "tests")
    import harness
    source, last = harness.source("decker-sdl"), " s grey rect to"
    if source.count(last) != 1:
        return "decker-sdl.slap: expected one rect"
    source = source.replace(last, " s grey shows to").replace("[shell str dk-point] [shell] effect", "[shell str dk-point] [shell] effect", 1)
    source = source.replace("'paint [shell", "(=c =rh =rw =y =x [x y rw rh c] list print) =shows\n'paint [shell", 1)
    env = dict(os.environ, SHOTS="9", EVENTS="1 resize 1100 700\n3 mousemove 200 300\n3 mousedown 200 300\n5 mouseup 200 300\n6 keydown 9\n6 keyup 9\n")
    r = subprocess.run(["./slap-asan", "--headless", deck], input=source, env=env, capture_output=True, text=True, timeout=120)
    if r.returncode:
        return f"decker-sdl.slap ended with {r.returncode}: {r.stderr[-400:]}"
    with open(d + "/c", "wb"):
        pass
    x, y = (200 - 38) // 2, (300 - 8) // 2
    turns = f"tick 2\nmove {x} {y}\ndown\ntick 2\nmove {x} {y}\nup\ntick 1\nkeydown 9\nkeyup 9\ntick 4\ndump\n"
    subprocess.run([player, deck, d + "/c"], input=turns, capture_output=True, text=True, timeout=120)
    with open(d + "/c", "rb") as f:
        w, h, want = picture(f.read())
    shown = [[0] * 1100 for _ in range(700)]
    for x, y, rw, rh, c in (map(int, q) for q in re.findall(r"^\[(-?\d+) (-?\d+) (\d+) (\d+) (\d)\]$", r.stdout.split("shot", 1)[1], re.M)):
        for row in shown[y:y + rh]:
            row[x:x + rw] = [c] * rw
    greys = [3, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 0]
    left, top = (1100 - 2 * w) // 2, (700 - 2 * h) // 2
    bad = sum(shown[top + y][left + x] != greys[want[y // 2 * w + x // 2]] for y in range(2 * h) for x in range(2 * w))
    return f"the window differs in {bad} pixels" if bad else None


def fixed():
    """Decks that each hold on to something over a pack, by name, with what the user does. Each runs packed after each line, and never"""
    def page(click, rest=["tick 3", "dump"] * 8, top="", card="", more="", x=20):
        text = "on L x do f.text:(\"%j\" format list x),\"\\n\",f.text end\n"
        scripts = {"home.c": card.replace("HEAD\n", text), "home.0": top + "on click do\n" + text + click + "\nend"}
        widgets = {"b": {"type": "button", "size": [40, 16], "pos": [4, 2], "text": "b", "script": "home.0"}, "f": {"type": "field", "size": [200, 80], "pos": [4, 110], "style": "plain"},
                   "C": {"type": "canvas", "size": [60, 40], "pos": [215, 40]}, "D": {"type": "canvas", "size": [60, 40], "pos": [215, 90]}}
        return ("{deck}\nversion:1\ncard:0\nsize:[300,200]\n\n{card:home}\nscript:\"home.c\"\n{widgets}\n" + "".join(f"{n}:{json.dumps(o)}\n" for n, o in widgets.items()) + more + "\n"
                + "".join("{script:%s}\n%s\n{end}\n\n" % kv for kv in scripts.items()) + '{card:nxt}\n{widgets}\nf:{"type":"field","size":[60,20],"pos":[90,90]}\n'), ["tick 2", f"move {x} 8", "down", "tick 1", "up"] + rest
    yield "operands", *page("""x:(list image[8,8].map[0 dict 1]),(list (on h y do y+n end)),(list card.add["canvas" "zz"]),(list array["hello"]),(list sound[9]),sleep[6]
n:3 each i in range 9 image[3,3] end L[x[0].hist] L[x[1][4]] L[x[2].name] L[x[3].size] L[x[4].size] C.paste[x[0]] card.remove[x[2]] L[x[2].size]""")
    yield "top level", *page('sleep[1] me.event["foo" image[6,6].map[0 dict 1] (on h z do z+9 end)]', ["tick 3", "dump"] * 12, 'zq:image[4,4].map[0 dict 1]\nsleep[3]\non foo x y do f.text:f.text,"%j" format list x.hist sleep[2] f.text:f.text,"%j" format list y[3],zq.size end\n', "sleep[2]\nww:image[2,2]")
    yield "functions", *page("on mk n do on inc x do n:n+x n end on get do n end (list inc),list get end a:mk[1] b2:mk[5] a[0][4] sleep[2] b2[0][1] sleep[2] L[a[1][],b2[1][]] a:0 sleep[2] L[b2[0][3],b2[1][]]")
    yield "one picture", *page('i:image[10,10] C.paste[i] j:C.copy[] k:list i,j f.value:rtext.cat["x" i "y"] z:f.images[0] sleep[3] i[2,2]:1 L[z[2,2],k[0][2,2],j[2,2],(z=i)] D.paste[f.images[0]]')
    yield "slices", *page("""a:array[16 "u8"] b:a.slice[(4,8)] c:b.slice[(8,8)] d:a.slice[(2,4) "u16l"] e:a.slice[(12,9)] sleep[3] b[5]:77 d[1]:258 a[12]:9 e[6]:5 L[a[(0,16)]] a.size:20 a[13]:8 a:0 sleep[2]
L[b[(0,8)]] L[c[(0,8)]] L[d[(0,4)]] L[e[(0,9)]] c[0]:5 L[b[4]] b.size:20 sleep[2] b[0]:3 L[b[(0,8)]] L[d[(0,4)]] L[e.size]""")
    yield "a sound in two places", *page('s:sound[each v in range 2000 v%90 end] play[s] t:s sleep[3] t[1500]:55 s:0 each v in range 10 sound[9] end sleep["play"] L[t[1500]] play[t "loop"] t:0 sleep[20]')
    yield "a loop that goes on", *page('s:sound[each v in range 300 v%70 end] play[s "loop"] s[3]:99 s:0 sleep[20] play[0 "loop"]', card="on loop x do if x.size~300 x end end")
    yield "a transition", *page('go["nxt" (on tr c a b t do q:(0 unless q)+1 c.paste[b] c.paste[a 0,0,(200*t),100] end) 20]', ["tick 1", "dump"] * 20)
    yield "the focus over a transition", *page("", ["move 30 120", "down", "tick 1", "up", "text hi", "tick 3", "text jk"] + ["tick 3", "dump"] * 9 + ["text z"] + ["tick 3", "dump"] * 9,
        more='w:{"type":"canvas","size":[9,9],"pos":[280,2],"animated":1,"script":"home.w"}\n\n{script:home.w}\non view do if sys.frame~20 go["nxt" "SlideLeft" 5] end if sys.frame~40 go["home" "BoxIn" 5] end end\n{end}\n')
    yield "a program of its own", *page("""e:eval["p:image[3,3] on look do p.size end look" ("image","zz") dict (list image),1].value sleep[2] L[e[]]""")
    yield "a field that shows what it no longer holds", *page('f.style:"rich" f.value:rtext.cat["a" image[20,20].map[0 dict 1] "b"]', ["tick 2", "move 150 120", "down", "tick 1", "up"] + ["tick 4", "dump"] * 12,
        more='w:{"type":"canvas","size":[9,9],"pos":[280,2],"animated":1,"script":"home.w"}\n\n{script:home.w}\non view do if sys.frame~25 f.value:"other" each i in range 20 image[9,9] end end end\n{end}\n')
    yield "copies of widgets", *page("""t:1 each k i in "button","field","slider","grid","canvas" w:card.add[k] w.size:60,16 w.font:"body" w.volatile:t w.pattern:9 w.pos:60,20*i if k~"field" w.style:"code" w.text:"one\\ntwo" w.scroll:9 end if k~"grid" w.value:insert a with 1 2 end w.row:1 end
if k~"slider" w.value:9 end if k~"button" w.text:"q" w.value:1 end if k~"canvas" w.rect[1,1 9,9] end v:card.add[w] v.pos:130,20*i u:first card.paste[card.copy[w]] u.pos:200,20*i L[u.font.size,u.volatile,u.pattern,u.scroll] L[u.value] t:!t end""")
    yield "a handler that removes what it drew", *page('o:deck.add["card" "off"] w:o.add["field" "in"] i:image[2,2] deck.remove[o] o:0 sleep[1] each j in range 40 deck.cards.nxt.add["field"] image[9,9] end L[w.parent.name] L[w.name] L[i.size]')
    yield "a limit of a function", *page("""n:0 brush[on slow dx dy frame p do each x in range 100 y:x end image[2,2].map[0 dict 1] end] brush[on fast dx dy frame p do n:n+1 image[2,2].map[0 dict 1] end]
C.brush:"slow" C.line[(1,1) (40,9)] C.brush:"fast" C.line[(1,20) (40,29)] L[n]""")
    yield "what a list of lists holds", *page('d:() each i in range 3000 d:d,i end x:list 1 each i in range 21 x:(list x),(list x) end a:image[5,5] sleep[3] L[count x] L[count d] L[a.size] x:0 d:0 sleep[3] L[a.size]')
    yield "a value for the second try", *page('x:list 1 each i in range 19 x:(list x),(list x) end a:image[5,5] sleep[40] L[count x] L[a.size]', ["tick 3", "dump"] * 16)
    yield "a picture without pixels", *page("C.rect[1,1 9,9] D.fill[0,0] C.paste[image[0,0] 2,2,30,20] D.paste[image[0,0] 2,2,30,20 1] sleep[2] C.paste[image[(0,5)] 9,9,8,8 1]")
    for turn in range(15, 29):  # from before a transition to after it, and back. A key and a text in that one turn
        for what, does in (("a key", ["keydown 1073741904", "tick 1", "keyup 1073741904"]), ("a text", ["text q", "tick 1"])):
            yield f"{what} {turn} turns in, around a transition", *page("", ["move 30 120", "down", "tick 1", "up", "text hi", f"tick {turn}"] + does + ["tick 1", "dump"] * 4 + ["tick 20", "dump"] * 3,
                more='w:{"type":"canvas","size":[9,9],"pos":[280,2],"animated":1,"script":"home.w"}\n\n{script:home.w}\non view do if sys.frame~20 go["nxt" "SlideLeft" 5] go["home"] end end\n{end}\n')
    # A removed field that still has the focus keeps its number, so no new one may have it. 40 new ones take each number that is free, and the first of them the place where the focus is
    more = """gone:{"type":"field","size":[60,30],"pos":[60,2],"script":"home.g"}
v:{"type":"button","size":[9,9],"pos":[260,2]}
w:{"type":"canvas","size":[9,9],"pos":[280,2],"animated":1,"script":"home.w"}

{script:home.g}
on change do card.remove[me] end
{end}

{script:home.w}
on view do
 if sys.frame~60 each i in range 40 n:card.add["field" "n%i" format i] n.size:30,16 n.pos:(32*i%8),30+18*floor i/8 n.value:"x" if i~0 n.index:4 end end end
 if sys.frame>70 f.text:"%j" format list (each w k in card.widgets if k like "n*" w.value end end) end
end
{end}
"""
    yield "a field that is gone and has the focus", *page("", ["move 80 8", "down", "tick 1", "up", "text h"] + ["tick 10", "dump"] * 7 + ["text y", "keydown 1073741905", "keyup 1073741905"] + ["tick 10", "dump"] * 6, more=more)


def uses(own, source, scratch):
    """Plays each deck on both. Each has a folder of its own, so that several run at once, and the answers come in order"""
    global bad
    made = player(source, scratch + "/player")
    one, never = ["tick 2", "dump", "tick 5", "dump", "tick 20", "dump"], 1000000
    jobs = []  # (kind, name, path or text, lines, gap)
    for path in own:
        name = os.path.basename(path).split(".")[0]
        for what, lines in [("untouched", one)] + ([] if name in ALONE else [("clicked", events(random.Random(f"use {SEED} {name}")))]):
            jobs.append(("own", f"{name}, {what}", path, lines, 40))
    for i in range(PROGRAMS // 5):
        jobs.append(("asking", f"dialogs {i} of seed {SEED}", *asking(random.Random(f"ask {SEED} {i}")), 40))
    for name, deck, lines in fixed():
        for gap in (1, never):
            jobs.append(("fixed", f"{name}, packed each {gap} lines", deck, lines, gap))
    for i in range(PROGRAMS // 5):
        rng = random.Random(f"busy {SEED} {i}")
        deck, lines = busy(rng)
        gap = rng.choice([2, 7, never])  # packed after each second line, after seven, and never
        jobs.append(("busy", f"odd deck {i} of seed {SEED}, packed each {gap} lines", deck, lines, gap))

    def play(job):
        kind, _, deck, lines, gap = job
        with tempfile.TemporaryDirectory(dir=scratch) as d:
            if kind != "own":
                with open(d + "/it.deck", "w") as f:
                    f.write(deck)
                deck = d + "/it.deck"
            return used(deck, lines, made, d, gap)

    slowest, count, ends, dead = (0, ""), 0, 0, 0
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        for i, ((kind, name, deck, lines, _), (why, seconds, how)) in enumerate(zip(jobs, pool.map(play, jobs))):
            if kind == "own":
                count, ends, slowest = count + 1, ends + (how == "end"), max(slowest, (seconds, name))
                if how == "refused":
                    print(f"{name}: the same until it asked for a second deck, which decker.slap refuses")
            dead += kind == "busy" and how == "dead"
            if kind == "fixed" and how != "end":
                why = why or "Decker did not get to the end: " + how
            if why:
                bad += 1
                print(f"{name}: {why}")
                if kind == "busy" and len(sys.argv) > 4:
                    for end, text in ((".deck", deck), (".events", "\n".join(lines) + "\n")):
                        with open(f"{sys.argv[4]}/busy-{SEED}-{i}{end}", "w") as f:
                            f.write(text)
    # what is too long for the first pack but not for the next, as `packs` says. A deck that holds this for ever would never be packed otherwise
    deck, lines = next((deck, lines) for name, deck, lines in fixed() if name == "a value for the second try")
    with open(scratch + "/fixed.deck", "w") as f:
        f.write(deck)
    with open(scratch + "/events", "w") as f:
        f.write("\n".join(lines[:5] + ["tick 4", "packs", "packs"]) + "\n")
    with open("tests/decker-play.slap") as f:
        r = subprocess.run(["./slap", scratch + "/fixed.deck", scratch + "/events", scratch + "/slap", str(never)], stdin=f, capture_output=True, timeout=120)
    sizes = r.stdout.split()
    if r.returncode or len(sizes) != 2 or sizes[0] != b"-1" or sizes[1] == b"-1":
        bad += 1
        print(f"a value for the second try: wanted -1 and then a number of bytes, got {sizes}, exit {r.returncode} {r.stderr.decode()[-400:]}")
    if dead > 3 + PROGRAMS // 50:
        sys.exit(f"decker-refs: Decker itself died in {dead} of {PROGRAMS // 5} odd decks, and this expects at most {3 + PROGRAMS // 50}. So they say too little. Look at what ACTS of decker-refs.py asks for")
    why = window(source + "/examples/decks/transitions.deck", made, scratch)
    if why:
        bad += 1
        print(why)
    print(f"decker-refs: {count} uses of {len(own)} decks, of which Decker played {ends} to the end, and a window. The slowest took {slowest[0]:.1f} s, on {slowest[1]}")


WORDS = ["", "a", "B", "abc", "Hello", " two words ", "12", "-3.5", "0x1F", "a,b", "one\\ntwo", "x-y-z", "\\\"q\\\"", "zz"]
NAMES = ["a", "b", "c", "k"]
ONE = ["-", "!", "floor ", "ceil ", "cos ", "sin ", "tan ", "sqrt ", "unit ", "trim ", "sum ", "prod ", "raze ", "max ", "min ", "count ", "first ", "last ", "flip ", "keys ", "list ",
       "rows ", "cols ", "table ", "typeof ", "mag ", "heading ", "rev ", "distinct "]
TWO = ["+", "-", "*", "/", "%", "<", ">", "=", "&", "|", "~", ",", " split ", " fuse ", " dict ", " take ", " drop ", " in ", " unless ", " limit ", " like ", " fill ", " join ", " window ", " parse ", " format "]
SIZED = {" take ", " limit ", " window ", " join "}  # a large number there fills the memory, so it stays small
PATTERNS = ["%i", "%s", "%f", "%j", "%J", "%b", "%h", "%05i", "%-6s|", "%6s|", "%.2f", "%8.3f", "%c", "%C", "%l", "%u", "%q", "%a", "%v", "%r", "%i,%s", "%[x]i %[y]s", "%%", "%*s", "%2i%3s", "%o", "%H", "%e", "%p", "%r"]
CSV = ["a,b\\n1,2\\n3,x", "a\\n\\n1", "a, b\\n\\\"x,y\\\", 2", "a,b\\n1\\n2,3,4\\n", "", "one", "a,a\\n1,2", ",\\n,", "x,y,z\\n1,true,{\\\"a\\\":1}"]
XML = ["<a>b</a>", "<a b='c' d>x &amp; y<e/></a>", "x < y", "<a><b>1</b> <b>2</b></a>", "<!-- c --><p q=r>", "a  b\\n c&lt;", "<A B=\\\"1\\\"/>tail", "</x>y", "<![CDATA[<z>]]>"]
ODD = ["end", "do", "(", ")", "[", "]", "\"", "`", ":", ".", "..", "@", "$", "where", "from", "#", "\\q", "-", "while ", "else ", "on ", "send ", "with "]
LIKES = ["*", "a*", "*c", ".", "#", "a.c", "*b*", "`*", "", "abc"]


# NOTE: lilt is built with the merge sort of slap's prelude in place of qsort. Of a list and an atom, each can be less than the
# other for orderby, and numbers and texts can go in a circle: "10" < "9" as texts, and "9" < 9.5 < "10" as numbers. Then the
# order that qsort gives is its own: with libc's mergesort, lilt itself prints other rows.
# Where the order is a real one, each sort gives the same rows, since orderby never calls two rows equal. Alternative: leave
# out each program that sorts such values. It also leaves out what the rest of the program shows.
SORT = """#include <stdlib.h>
#include <string.h>
static void merge_sort(void*xs,size_t n,size_t size,int(*order)(const void*,const void*)){
	char*from=xs,*half=malloc(n*size+1),*to=half;
	for(size_t w=1;w<n;w*=2){
		for(size_t lo=0;lo<n;lo+=2*w){
			size_t mid=lo+w<n?lo+w:n,hi=mid+w<n?mid+w:n,i=lo,j=mid;
			for(size_t k=lo;k<hi;k++){
				int left=i<mid&&(j>=hi||order(from+i*size,from+j*size)<=0);
				memcpy(to+k*size,from+(left?i++:j++)*size,size);
			}
		}
		char*t=from;from=to,to=t;
	}
	if(from!=xs)memcpy(xs,from,n*size);
	free(half);
}
#define qsort merge_sort
"""


class Maker:
    def __init__(self, rng):
        self.rng = rng

    def number(self):
        return self.rng.choice(["0", "1", "2", "3", "-1", "7", "0.5", "-2.25", "12.5", "100", "1000000", "-4", ".1", "3.14159"])

    def small(self):
        return self.rng.choice(["0", "1", "2", "3", "5", "-1", "-2", "2.5"])

    def text(self):
        return '"' + self.rng.choice(WORDS) + '"'

    def atom(self):
        r = self.rng
        return r.choice([self.number, self.text, self.number, lambda: r.choice(NAMES), lambda: "()", lambda: "nil"])()

    def items(self, deep):
        return "(" + ",".join(self.value(deep - 1) for _ in range(self.rng.randint(2, 4))) + ")"

    def mixed(self):  # numbers, texts, lists and dicts in one list, for orderby
        r = self.rng
        return "(" + ",".join("(list " + r.choice([self.atom(), self.atom(), self.items(1), f"({self.text()} dict {self.number()})"]) + ")" for _ in range(r.randint(2, 9))) + ")"

    def table(self):
        r = self.rng
        columns = r.sample(["a", "b", "c", "value", "k"], r.randint(1, 3))
        cells = [self.number() if i % 2 == 0 else self.text() for _ in range(r.randint(0, 4)) for i in range(len(columns))]
        return "(insert " + " ".join(columns) + " with " + " ".join(cells) + " end)"

    def value(self, deep):
        r = self.rng
        if deep <= 0:
            return self.atom()
        make = r.randrange(18)
        if make < 3:
            return self.items(deep)
        if make == 3:
            return self.table()
        if make == 4:
            return f"({self.items(deep)} dict {self.items(deep)})"
        if make < 7:
            return "(" + r.choice(ONE) + self.value(deep - 1) + ")"
        if make == 7:
            return "(" + r.choice(ONE) + "@" * r.randint(1, 2) + self.value(deep - 1) + ")"
        if make == 8:
            return self.query(deep)
        if make == 9:
            return f"({self.value(deep - 1)})[{self.value(deep - 2)}]"
        if make == 10:
            return f'("{r.choice(PATTERNS)}" {r.choice(["parse", "format"])} {self.value(deep - 1)})'
        if make == 15:
            return f'("{self.patterns()}" parse "{"".join(r.choice(["x", "a", "b", "c", "12", " ", "-3", "a,b"]) for _ in range(r.randint(0, 4)))}")'
        if make == 11:
            return f"(range {self.small()})" if r.randrange(3) else f"({self.small()} cross {self.table()})"
        if make == 12:
            return f'({self.value(deep - 1)} like "{r.choice(LIKES)}")'
        op = r.choice(TWO)
        left = self.small() if op in SIZED and r.randrange(3) else f"({self.value(deep - 1)})" if op not in SIZED else self.text()
        return f"({left}{op}{self.value(deep - 1)})"

    def patterns(self):  # some patterns in a row, where one after a failure must fail too
        r = self.rng
        taken = lambda: "%" + r.choice(["", "", "-", "2", "3"]) + r.choice(["ra", ".2rab", ".3rabc", "oa", ".2oab", "r,", "o "])
        return "".join(r.choice([taken, taken, lambda: "%i", lambda: "%s", lambda: "%2i", lambda: "x", lambda: "%f", lambda: "%v"])() for _ in range(r.randint(1, 3))) + r.choice(["", "%m", "%m%n", "%z"])

    def query(self, deep):
        r = self.rng
        column = lambda: r.choice(["a", "b", "value", "index", "c", "k", "first value", "count a", "a+1", "gindex", '"x"', "-a", "(b)", "list a", "column", "3", "-2.5", "a.b", "[a]", "(a),b", ".5", "$a", "@a", "first (b)"])
        columns = " ".join((r.choice(["", "", "p:", "q:", '"r s":']) + column()) for _ in range(r.randint(0, 3)))
        clauses = ["", "where " + r.choice(["value", "a", "b>1", "a=b", "index<2", "!index"]), "by " + r.choice(["a", "b", "value", "index%2"]), "orderby " + r.choice(["a", "b", "value", "value", "-index", "list value"]) + r.choice([" asc", " desc"])]
        return f"({r.choice(['select', 'select', 'extract', 'update'])} {columns} {' '.join(r.choice(clauses) for _ in range(r.randint(0, 2)))} from {r.choice([self.table(), self.value(deep - 1), self.mixed()])})"

    def line(self):
        r = self.rng
        name, other = r.choice(NAMES), r.choice(NAMES)
        make = r.randrange(21)
        if make == 0:
            return f"{name}:{self.value(2)}"
        if make == 1:
            return f"{name}[{self.atom()}]:{self.value(1)} show[{name}]"
        if make == 2:
            return f"{name}.{other}:{self.value(1)} show[{name} {name}.{other}]"
        if make == 3:
            return f"show[{name}..{other}]"
        if make == 4:
            return f"show[each v k i in {self.value(2)} (list k),(list v),i end]"
        if make == 5:
            return f"on f x y do if x {self.value(1)} elseif y x else {name}:y end end show[f[{self.value(1)} {self.atom()}] f@{self.value(1)} {name}]"
        if make == 6:
            return f"i:0 while i<{r.randint(0, 4)} i:i+1 {name}:{name},{self.atom()} end show[{name} i]"
        if make == 7:
            return f"local {name}:{self.value(1)} show[{name}[{self.small()}] {name}.a]"
        if make == 8:
            return f'print["{r.choice(PATTERNS)} {r.choice(PATTERNS)}" {self.value(1)} {self.value(1)}]'
        if make == 9:
            return f'show[readcsv["{r.choice(CSV)}"{r.choice(["", " " + chr(34) + "".join(r.choice("sifbLIBTj_") for _ in range(r.randint(0, 4))) + chr(34)])}] writecsv[{self.value(1)}]]'
        if make == 10:
            return f'show[readxml["{r.choice(XML)}"] writexml[readxml["{r.choice(XML)}"] {r.randrange(2)}] writexml[{self.value(1)}]]'
        if make == 11:
            return f"show[eval[{self.text()} ((list {self.text()}) dict list {self.atom()}) {r.randrange(2)}] eval[\"{name}:x+1 x\" (list \"x\") dict list {self.value(1)}]]"
        if make == 12:
            return f"sys.seed:{r.randrange(99)} show[random[{self.value(1)}] random[{self.atom()} {self.small()}] random[] sys.seed]"
        if make == 13:
            return f"show[bits.{r.choice(['and', 'or', 'xor'])}[{self.value(1)} {self.atom()}] bits.decode[{self.small()} {self.value(1)}] bits.encode[{self.small()} {self.value(1)}]]"
        if make == 14:
            outer = r.choice(["", "on g x do x+10 end "])
            return f"{outer}on h do {r.choice(['', f'local {name}:{self.atom()}', 'on g x do x*3 end'])} send {r.choice(['g', 'g', name])}[{self.small()}] end show[h[] send {r.choice(['g', 'h', name])}[{self.small()}]]"
        if make == 15:  # An exact root shows a wrong last bit in its floor. The answers stay small, since macOS's own pow misses the last bit of 1 in some 400, and a large number shows it
            return f"show[floor {r.choice(['1', '1000'])}*({r.choice(['(range 30)^3', '(range 9)+0.5', self.number()])})^({r.choice(['1/3', '2/3', '-2/3', '0.5', '1.5', '-0.1', '-3', '2'])})]"
        return f"show[{self.value(3)}]"

    def program(self):
        text = "a:1 b:\"text\" c:3,4,5 k:(\"a\",\"b\") dict 1,2\n" + "\n".join(self.line() for _ in range(12)) + "\n"
        if self.rng.randrange(6) == 0:  # a text may end inside a string
            text += self.rng.choice(['show["', 'show["abc', f'{self.rng.choice(NAMES)}:"', '"a\\n', 'show[eval["\\""]]'])
        # one of four has a piece taken out, put in or moved, and then its error must be the same one. It ends before it runs, since it could go on for ever
        if self.rng.randrange(4) == 0:
            parts = re.findall(r"\w+|\s+|.", text)
            at = self.rng.randrange(len(parts))
            parts[at : at + self.rng.randrange(2)] = [self.rng.choice([*parts, *ODD])]
            text = "exit[0]\n" + "".join(parts)
        return text


# Reads each deck of its arguments and writes it beside the first, or says why not
DECK_PROGRAM = """'terminal platform  'files platform
"./examples/lib/deck.slap" import
args (=path deck-new (path read (fail) else deck-read {'ok (drop deck-write =text path ".slap" cat text) 'no (=why path ".no" cat why)} case write (fail) else drop) build drop) each
"""
# NOTE: A random deck runs on a lilt with ASan. Alternative: the plain one. It reads past the end of its memory where a value has the wrong type or a block is cut short,
# and what it writes then is chance. With ASan it stops there, and that deck counts as one that broke lilt.
NUMBERS = ["0", "1", "-1", "2", "3", "7.5", "0.25", "-3.75", "-40", "99", "250", "300", "5000", "70000", "0.05", "1e3", "-0", "12.3456789", "33", "31"]
TEXTS = ["", "a", "abc", "two words", "12", "-3.5", "none", "solid", "invert", "transparent", "plain", "code", "rich", "center", "right", "rect", "check", "invisible", "vert", "bar", "compact", "horiz",
         "body", "menu", "mono", "tiny", "field", "button", "slider", "grid", "canvas", "contraption", "card", "big", "small", "%05.2f", "sbi", "{l}x{r}", "a:b", "</b>", "é“x”", "☃", "\\n\\\"", "on click do\\n go[1]\\nend", "A"]
FIELDS = ["name", "type", "size", "pos", "locked", "animated", "volatile", "script", "font", "pattern", "show", "text", "style", "value", "shortcut", "border", "scrollbar", "align", "scroll", "interval", "step",
          "format", "headers", "lines", "bycell", "widths", "row", "col", "image", "draggable", "brush", "scale", "clip", "def", "widgets"]
TYPICAL = {"type": ["button", "field", "slider", "grid", "canvas", "contraption"], "show": ["solid", "invert", "transparent", "none"], "font": ["body", "menu", "mono", "tiny"], "def": ["big", "small"],
           "style": ["rect", "check", "invisible", "round", "plain", "code", "rich", "vert", "bar", "compact", "horiz"], "align": ["left", "center", "right"]}
PAIRS = {"size", "pos", "interval"}


class Decks:
    def __init__(self, rng, decks):
        self.rng, self.decks = rng, decks

    def number(self):
        return self.rng.choice(NUMBERS)

    def text(self):
        return '"' + self.rng.choice(TEXTS) + '"'

    def list(self, n):
        return "[" + ",".join(self.number() for _ in range(n)) + "]"

    def block(self):
        r = self.rng
        kind = r.choice(["IMG0", "IMG1", "IMG2", "IMG3", "IMG3", "SND0", "SND1", "DAT0", "DAT3", "DAT7", "DATa", "IMG9", "ZZZ0", "img2"])
        w, h = r.choice([(0, 0), (1, 1), (8, 2), (9, 3), (5, 7), (16, 16), (3, 0), (20, 9)])
        head = bytes([0, w, 0, h]) if "IMG" in kind.upper() else b""
        n = w * h
        if kind == "IMG3":  # codes of the smallest size, most of them for plain pixels, and now and then a new code or a clear
            bits, width, body, count = 4, 3, bytearray(), 1
            codes, held = [r.choice([0, 1, 0, 1, 2, 3, 4, 6, 7, 5]) for _ in range(n)], 3
            for c in codes:
                bits |= c << held
                held += width
            body = (bits >> 0).to_bytes(held // 8 + 1, "little")
            body = bytes([2]) + body
        else:
            body = bytes(r.choice([0, 1, 1, 2, 7, 33, 255, r.randrange(256)]) for _ in range(max(0, r.choice([n, n, n * 2, (w + 7) // 8 * h, n // 2, 3]))))
        text = base64.b64encode(head + body).decode()
        if r.randrange(5) == 0 and text:
            at = r.randrange(len(text))
            text = text[:at] + r.choice(["", "=", "A", "/", "zz", "-"]) + text[at + r.randrange(3) :]
        return "%%" + kind + text

    def odd(self, deep=2):
        r = self.rng
        make = r.randrange(14)
        if make < 3:
            return self.number()
        if make < 6:
            return self.text()
        if make == 6:
            return r.choice(["null", "true", "false", "", "nope", "[", '"open', "%%", "{}", "[]", "<>"])
        if make == 7:
            return '"' + self.block() + '"'
        if make == 8:
            return self.block()
        if deep and make < 11:
            return "[" + ",".join(self.odd(deep - 1) for _ in range(r.randint(0, 4))) + "]"
        if deep and make == 11:
            return "{" + ",".join((self.text() if r.randrange(4) else self.number()) + ":" + self.odd(deep - 1) for _ in range(r.randint(0, 3))) + "}"
        if deep and make == 12:
            return "<" + ",".join(self.text() + ":[" + ",".join(self.odd(0) for _ in range(r.randint(0, 3))) + "]" for _ in range(r.randint(0, 3))) + ">"
        return self.list(r.randint(1, 5))

    def column(self, make, n):
        return "[" + ",".join(make() for _ in range(n)) + "]"

    def rich(self):
        r = self.rng
        n = r.randint(0, 3)
        parts = ['"text":' + self.column(self.text, n), '"font":' + self.column(lambda: r.choice(['""', '"menu"', "3"]), n),
                 '"arg":' + self.column(lambda: r.choice(['""', '""', '"go"', '"' + self.block() + '"']), n), '"pat":' + self.column(lambda: r.choice(["1", "1", "32", "300", '"1"']), n), '"more":[1]']
        r.shuffle(parts)
        return "{" + ",".join(parts[: r.choice([5, 4, 4, 3, 2])]) + "}"

    def table(self):
        r = self.rng
        n = r.randint(0, 3)
        return "{" + ",".join(f'"{k}":' + self.column(lambda: r.choice([self.number, self.text, self.number, self.block])(), n) for k in r.sample(["a", "b", "c c", "_hideby"], r.randint(0, 3))) + "}"

    def value(self, key, kind):
        r = self.rng
        if r.randrange(9) == 0:
            return self.odd()
        if key in TYPICAL:
            return '"' + r.choice(TYPICAL[key]) + '"'
        if key in PAIRS:
            return self.list(2) if r.randrange(8) else self.list(r.randint(0, 3))
        if key == "image":
            return '"' + self.block() + '"'
        if key == "value":
            return {"field": r.choice([self.text, self.rich, self.rich]), "grid": self.table}.get(kind, self.number)()
        if key == "clip":
            return self.list(4)
        if key == "widths":
            return self.list(r.randint(0, 4))
        if key == "scale":
            return r.choice(["0.05", "0.5", "1", "2", "3.3", "7", "0.1"])
        if key == "widgets":
            return "{" + ",".join(f'"{n}":' + self.widget(None) for n in r.sample(["a", "b", "c", "b1"], r.randint(0, 3))) + "}"
        if key in ("script", "text", "format", "shortcut", "name"):
            return self.text()
        return self.number()

    def widget(self, kind):
        r = self.rng
        keys = r.sample(FIELDS[2:], r.randint(0, 12))
        if kind and r.randrange(3):
            keys = [k for k in keys if k != "widgets" or kind == "contraption"]
        parts = [f'"{k}":{self.value(k, kind)}' for k in keys]
        if kind:
            parts += [f'"type":"{kind}"'] + (['"def":"' + r.choice(TYPICAL["def"]) + '"'] if kind == "contraption" else [])
            r.shuffle(parts)
        return "{" + ",".join(parts) + "}"

    def widgets(self, inside):
        r = self.rng
        kinds = TYPICAL["type"][: 5 if inside and r.randrange(6) else 6]
        return "{widgets}\n" + "".join(f"{n}:{self.widget(r.choice(kinds))}\n" for n in [r.choice(["a", "b", "c", "b1", "button1", "a{c}b", "", "x y"]) for _ in range(r.randint(0, 5))])

    def part(self):
        r = self.rng
        make = r.randrange(9)
        name = r.choice(["home", "card1", "big", "small", "", "x{r}", "home"])
        lines = lambda keys: "".join(f"{k}:{self.value(k, None)}\n" for k in r.sample(keys, r.randint(0, len(keys))))
        if make == 0:
            return "{fonts}\n" + "".join(f'{r.choice(["tiny", "body", "other"])}:"%%FNT{r.randrange(3)}' + base64.b64encode(bytes([r.choice([0, 3, 8, 9]), r.choice([0, 1, 2]), 1]) + bytes(r.randrange(256) for _ in range(r.randrange(40)))).decode() + '"\n' for _ in range(2))
        if make == 1:
            return "{sounds}\n" + "".join(f'{r.choice(["ping", "pong"])}:{r.choice([self.odd(1), chr(34) + "%%SND0AAECAwQF" + chr(34)])}\n' for _ in range(2)).replace(":[", ":1 [")
        if make < 5:
            return f"{{card:{name}}}\n" + lines(["name", "image", "script", "other"]) + self.widgets(False)
        if make == 5:
            return f"{{module:{name}}}\n" + lines(["name", "description", "version"]) + "{data}\n" + "".join(f"{k}:{self.odd()}\n" for k in r.sample(["a", "b", "{l}", "a b"], r.randint(0, 3))) + "{script}\nmod:1 a/b <{s}x\n{end}\n"
        if make == 6:
            return "{script:" + r.choice(["home.0", "abc", "0", "x y"]) + "}\non click do\n {l} # {r}\nend\n{end}\n"
        if make == 7:
            return r.choice(["# a note\n", "\n\n", "garbage\n", "{deck}\n" + lines(["name", "author", "size"]), "{nothing}\n", "{widgets}\n"])
        return self.prototype(name)

    def prototype(self, name):
        r = self.rng
        lines = [f"{k}:{self.value(k, None)}\n" for k in r.sample(["name", "image", "script", "description", "version", "template"], r.randint(0, 2))]
        lines += [f"size:{self.list(2)}\n"] * r.randrange(2) + [f"margin:{self.list(4)}\n"] * r.randrange(2) + [f"resizable:{r.randrange(2)}\n"] * r.randrange(2)
        if r.randrange(3) == 0:
            lines.append("attributes:{" + ",".join(f'"{k}":["a",{self.text()},{self.number()}]' for k in r.sample(["name", "label"], r.randint(1, 2))) + ',"type":["bool","nope","rich"]}\n')
        r.shuffle(lines)
        return f"{{contraption:{name}}}\n" + "".join(lines) + self.widgets(True)

    def made(self):
        r = self.rng
        keys = ["card", "size", "esize", "locked", "script", "name", "author", "corners", "patterns", "animations", "version", "other"]
        special = {"esize": lambda: self.list(2), "patterns": lambda: '"' + self.block() + '"', "animations": lambda: "[" + ",".join(self.list(r.randint(0, 4)) for _ in range(r.randint(0, 5))) + "]"}
        head = "".join(f"{k}:{special.get(k, lambda: self.value(k, None))()}\n" for k in r.sample(keys, r.randint(0, 8)))
        return "{deck}\n" + head + self.prototype("big") * r.randrange(2) + self.prototype("small") * r.randrange(2) + "".join(self.part() for _ in range(r.randint(0, 7)))

    def changed(self):
        r = self.rng
        # lilt runs a module's script when it reads a deck, and deck.slap does not: no changed script may store to the deck's data
        lines = re.sub(r"\bdata(?=[.\[])", "date", r.choice(self.decks)).split("\n")
        for _ in range(r.randint(1, 8)):
            at = r.randrange(len(lines))
            line = lines[at]
            make = r.randrange(7)
            if make == 0:
                del lines[at : at + r.randint(1, 3)]
            elif make == 1:
                lines.insert(r.randrange(len(lines)), line)
            elif make == 2 and lines:
                other = r.randrange(len(lines))
                lines[at], lines[other] = lines[other], line
            elif make == 3 and line:
                i = r.randrange(len(line))
                lines[at] = line[:i] + r.choice(["", "{", "}", ":", '"', ",", "0", "A", "%%", "</script>"]) + line[i + r.randrange(3) :]
            else:  # another value for one of its keys
                found = list(re.finditer(r'"(\w+)":("[^"]*"|-?[\d.]+|\[[^\[\]]*\])', line))
                if found:
                    m = r.choice(found)
                    lines[at] = line[: m.start(2)] + self.value(m[1], None) + line[m.end(2) :]
            lines = lines or [""]
        return "\n".join(lines)


def decks(paths, lilt, lilt_cwd, names):
    """Reads and writes each deck on both. lilt's own failures count as lost, but slap must get through those decks too."""
    global bad, lost, refused
    for path in paths:
        for end in (".slap", ".no", ".lilt"):
            if os.path.exists(path + end):
                os.remove(path + end)
    done = 0
    while done < len(paths):  # a deck that stops slap is counted, and the next run goes on behind it
        r = subprocess.run([os.path.abspath("slap"), *paths[done:]], input=DECK_PROGRAM.encode(), capture_output=True, timeout=60 + len(paths))
        while done < len(paths) and (os.path.exists(paths[done] + ".slap") or os.path.exists(paths[done] + ".no")):
            done += 1
        if r.returncode:
            bad += 1
            print(f"{names[done]}: slap stops\n  {r.stderr.decode()[:400]}")
            if len(sys.argv) > 4:
                shutil.copy(paths[done], sys.argv[4])
            done += 1
    for path, name in zip(paths, names):
        with open(path + ".lil", "w") as f:
            f.write(f'write["{path}.lilt" newdeck[read["{path}" "text"]]]' if not path.endswith(".deck") else f'write["{path}.lilt" read["{path}"]]')
        try:
            r = subprocess.run([lilt, path + ".lil"], capture_output=True, timeout=20, cwd=lilt_cwd, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0:allocator_may_return_null=1"})
        except subprocess.TimeoutExpired:
            r = None
        if r is None or r.returncode or not os.path.exists(path + ".lilt"):
            lost += 1
            continue
        with open(path + ".lilt", "rb") as f:
            want = f.read()
        got = b""
        if os.path.exists(path + ".no"):  # it says so of no deck but one with more pixels than it takes
            with open(path + ".no", encoding="utf-8") as f:
                got = f.read().encode()
            if b"pixels at most" in got:
                if name == path:  # one of Decker's own, which are all small enough
                    bad += 1
                    print(f"{name}: deck.slap refuses it: {got.decode()}")
                else:
                    refused += 1
                continue
        if os.path.exists(path + ".slap"):
            with open(path + ".slap", "rb") as f:
                got = f.read()
        if got != want:
            bad += 1
            at = next((i for i, (x, y) in enumerate(zip(want, got)) if x != y), min(len(want), len(got)))
            print(f"{name}: differs from byte {at} on\n  C    {want[max(0, at - 60) : at + 60]}\n  slap {got[max(0, at - 60) : at + 60]}")
            if len(sys.argv) > 4:
                shutil.copy(path, f"{sys.argv[4]}/{os.path.basename(path)}")


with tempfile.TemporaryDirectory() as scratch:
    decker, LILT = scratch + "/decker", scratch + "/decker/c/build/lilt"
    shutil.copytree(sys.argv[1], decker, ignore=shutil.ignore_patterns(".git", "build"))
    os.makedirs(decker + "/c/build", exist_ok=True)
    with open(decker + "/c/lilt.c", encoding="utf-8") as f:
        text = f.read()
    with open(decker + "/c/lilt.c", "w", encoding="utf-8") as f:
        f.write(SORT + text)
    made = subprocess.run(["make", "lilt"], cwd=decker, capture_output=True, timeout=300)
    if made.returncode:
        sys.exit("decker-refs: make lilt failed: " + made.stderr.decode("latin-1")[-2000:])
    # a deck's module is a script, so a test that takes one from a deck gets its script instead
    def module(m):
        with open(f"{decker}/{m[1]}", encoding="utf-8") as f:
            deck = f.read()
        script = re.search(r"\{module:" + m[2] + r"\}.*?\{script(?::\w*)?\}\n(.*?)\n\{end\}", deck, re.S)
        if not script:
            sys.exit(f"decker-refs: found no script of the module {m[2]} in {m[1]}")
        with open(f"{decker}/{m[2]}.lil", "w", encoding="utf-8") as f:
            f.write(script[1])
        return f'eval[read["{m[2]}.lil"]].vars.module'
    names = sorted(os.listdir(decker + "/tests"))
    tests = [f"tests/{n}" for n in names if n.endswith(".lil") and n not in NEEDS_DECKS] + ["tests/puzzles/top10.lil", "tests/puzzles/weeklychallenge.lil"]
    for test in tests:
        with open(f"{decker}/{test}", encoding="utf-8") as f:
            text = re.sub(r'import\["(examples/decks/\w+\.deck)"\]\.(\w+)', module, f.read())
        # a puzzle goes as a whole, and elsewhere a line stands alone
        parts = re.split(r"(?m)^(?=problem\[)", text) if "puzzles" in test else text.splitlines(True)
        with open(f"{decker}/{test}", "w", encoding="utf-8") as f:
            f.write("".join(part for part in parts if not NEEDS_DECKS_PART.search(part)))
        compare(f"{test} on slap-asan", test, decker, "slap-asan")
        took = compare(test, test, decker)
        if took[1] > 1:
            print(f"{test} takes {took[0]:.2f} s in C and {took[1]:.2f} s in slap")
    for name, what in NEEDS_DECKS.items():
        print(f"{name} is not run, since it needs {what}")
    for i in range(PROGRAMS):
        with open(decker + "/random.lil", "w") as f:
            f.write(Maker(random.Random(f"{SEED} {i}")).program())
        before = bad
        compare(f"random program {i} of seed {SEED}", "random.lil", decker)
        if bad > before and len(sys.argv) > 4:
            shutil.copy(decker + "/random.lil", f"{sys.argv[4]}/{SEED}-{i}.lil")
    own = sorted(f"{decker}/{d}/{n}" for d in ("examples/decks", "tests/dom") for n in os.listdir(f"{decker}/{d}") if n.endswith((".deck", ".deck.html")))
    decks(own, LILT, decker, own)
    checked = subprocess.run(["cc", "-O1", "-w", "-fsanitize=address", "-o", LILT + "-asan", "c/lilt.c", '-DVERSION="0"', "-lm"], cwd=decker, capture_output=True, timeout=300)
    if checked.returncode:
        sys.exit("decker-refs: lilt with ASan does not build: " + checked.stderr.decode("latin-1")[-2000:])
    small = []
    for path in own:
        if os.path.getsize(path) < 40000:
            with open(path, encoding="utf-8") as f:
                small.append(f.read())
    for first in range(0, PROGRAMS, 50):
        paths, names = [], []
        for i in range(first, min(first + 50, PROGRAMS)):
            rng = random.Random(f"deck {SEED} {i}")
            maker = Decks(rng, small)
            paths.append(f"{scratch}/{SEED}-{i}.deck")
            names.append(f"random deck {i} of seed {SEED}")
            with open(paths[-1], "w", encoding="utf-8") as f:
                f.write(maker.changed() if rng.randrange(3) == 0 else maker.made())
        decks(paths, LILT + "-asan", decker, names)
    uses([path for path in own if "/examples/" in path], sys.argv[1], scratch)
print(f"decker-refs: {len(tests)} tests, {PROGRAMS} random programs, {len(own)} decks and {PROGRAMS} random decks, {bad} differ, {refused} have more pixels than deck.slap takes, and {lost} broke lilt itself")
if lost > 3 + PROGRAMS // 20:  # normal is 1 of 120
    sys.exit(f"decker-refs: lilt broke on {lost} of {len(tests)} tests and {PROGRAMS} random programs and decks, and this expects at most {3 + PROGRAMS // 20}. So they say too little. Look at what class Maker and class Decks make, or at how lilt was built")
if refused > 3 + PROGRAMS // 100:  # normal is 1 of 1200
    sys.exit(f"decker-refs: deck.slap refused {refused} of {PROGRAMS} random decks for their pixels, and this expects at most {3 + PROGRAMS // 100}. Look at DK-ROOM, or at what class Decks makes")
sys.exit(bool(bad))
