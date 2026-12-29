"""python3 prototype/test.py [first last]: the programs, the refusals, the Lua port, then random typed programs.
Each runs on a plain build and on an ASan build that overwrites what it releases, and the random ones
also on an interpreter below that never frees anything."""
import ast, atexit, glob, os, random, re, shutil, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
TMP = tempfile.mkdtemp()
atexit.register(shutil.rmtree, TMP)
BINS = (TMP + "/pile", TMP + "/pile-asan")
sys.setrecursionlimit(10000)
import threading
NAMES=threading.local()
D={'i':'7','s':'[1 2]','S':'[[97 98] [99]]','R':"{'a 3 'b [5]}"}
ELEM={'Pi':'i','Ps':'s','PR':'R'}; FIN={'Pi':'s','Ps':'S'}
WORDS='''
('x let x (3 mul) map) 'w-tri let
('x let pile (x (push) each 9 push) build) 'w-add9 let
('x let x w-add9 w-tri sum) 'w-sum let
('x let pile (x push x w-tri push) build) 'w-two let
('x let x w-two (w-sum) map) 'w-deep let
'''
WORDS+='''
'w-rs [int list pile int] [int list pile] effect
('n let n 0 gt (pile (n push n 1 plus push) build push n 1 sub w-rs) () if) 'w-rs let
'w-mk [int] [int list] effect
('n let pile (n push) build w-add9 'l let n 0 gt (n 1 sub w-mk l cat) (l) if) 'w-mk let
'''
def g(r,st,env,d,n):
    out=[]
    for _ in range(r.randint(1,n)):
        t=st[-1] if st else None; c=[]
        def a(w,f): c.append((w,f))
        def lit(ty):
            def f(): out.append(D[ty] if ty!='i' else str(r.randint(0,9))); st.append(ty)
            return f
        for ty in 'isSR': a(1,lit(ty))
        def eff(code,k,*push):
            def f():
                out.append(code)
                if k: del st[-k:]
                st.extend(push)
            return f
        if env:
            def nm():
                x,ty=r.choice(env); out.append(x); st.append(ty)
            a(5,nm)
        if t in('i','s','S','R'):
            def let():
                NAMES.n+=1; x="n%d"%NAMES.n; out.append("'%s let"%x); env.append((x,st.pop()))
            a(4,let); a(1,eff('drop',1)); a(2,eff('dup',0,t)); a(1,eff('print',1))
            if len(st)>1 and st[-2] in D:
                u=st[-2]; a(1,eff('swap',2,t,u)); a(1,eff('over',0,u))
        if t=='i':
            a(1,eff('1 plus 1023 band',1,'i')); a(2,eff('7 band w-mk',1,'s'))
            if len(st)>1 and st[-2]=='i': a(1,eff('plus 1023 band',2,'i'))
            if len(st)>1 and st[-2]=='Ps': a(3,eff('3 band w-rs',1))
        if t=='s':
            for w,o in (('w-tri','s'),('w-add9','s'),('w-sum 1023 band','i'),('w-two','S'),('reverse','s'),('dup len nip 2 div 0 swap slice' ,'s'),('len nip','i')):
                if len(w)<16: a(1,eff(w,1,o))
            a(1,eff("0 get {'ok (nip) 'no (drop drop 4)} case",1,'i'))
            if len(st)>1 and st[-2]=='s': a(1,eff('cat',2,'s')); a(1,eff('eq',2,'i'))
        if t=='S':
            a(2,eff("0 get {'ok (nip) 'no (drop drop [8])} case",1,'s')); a(1,eff('(w-tri) map',1,'S')); a(1,eff('reverse',1,'S'))
            if len(st)>1 and st[-2]=='S': a(1,eff('cat',2,'S'))
        if t=='R': a(1,eff("'a at",1,'i')); a(2,eff("'b at",1,'s'))
        if t in ELEM:
            e=ELEM[t]
            def push():
                b=[t]; code,b=bal(r,b,env,d-1,2,b+[e]) if d>0 else (D[e],b+[e])
                out.append(code+' push')
            a(6,push); a(2,eff("pop {'ok (drop) 'no (drop)} case",0)); a(2,eff("0 get {'ok () 'no (drop %s)} case"%D[e],0,e)) 
            a(1,eff("%s 0 set drop"%D[e],0)); a(1,eff('len',0,'i'))
        if t=='Q':
            for k,p in (('p','Pi'),('q','Ps')):
                def ed(k=k,p=p):
                    code,_=bal(r,[p],env,d-1,3,[p]) if d>0 else ('',0); out.append("(%s) '%s edit"%(code,k))
                a(5,ed)
        if d>0:
            def loop():
                k=r.randint(0,3); code,_=bal(r,list(st)+['i'],env,d-1,4,list(st)); src=r.choice(['[1 2 3]','[4]']+[x for x,ty in env if ty=='s']); out.append("%s (%s) each"%(src,code))
            def loopS():
                code,_=bal(r,list(st)+['s'],env,d-1,4,list(st)); src=r.choice([D['S']]+[x for x,ty in env if ty=='S']); out.append("%s (%s) each"%(src,code))
            def wh():
                NAMES.n+=1; x="n%d"%NAMES.n
                code,_=bal(r,list(st),env+[(x,'i')],d-1,4,list(st)); out.append("%d (dup 0 gt) ('%s let %s %s 1 sub) while drop"%(r.randint(0,3),x,code,x))
            def build():
                p=r.choice(['Pi','Ps','Q']); code,b=bal(r,list(st)+[p],env,d-1,5,list(st)+[p]) 
                out.append({'Pi':'pile','Ps':'pile','Q':"{'p pile 'q pile}"}[p]+" (%s) build"%code)
                if p=='Q':
                    if r.random()<.5: out.append("'p at"); st.append('s')
                    else: out.append("'q at"); st.append('S')
                else: st.append(FIN[p])
            def iff():
                ty=r.choice('isS'); c1,_=bal(r,list(st),env,d-1,3,list(st)+[ty]); c2,_=bal(r,list(st),env,d-1,3,list(st)+[ty]); out.append("%d (%s) (%s) if"%(r.randint(0,1),c1,c2)); st.append(ty)
            a(4,loop);a(4,loopS);a(4,wh);a(8,build);a(2,iff)
            if len(st)>1 and t in D:
                def dip():
                    top=st.pop(); s2=list(st); code,_=bal(r,s2,env,d-1,3,list(st)); out.append("(%s) dip"%code); st.append(top)
                a(4,dip)
        r.choices([f for _,f in c],[w for w,_ in c])[0]()
    return ' '.join(out)
def bal(r,st,env,d,n,want):
    env=list(env); code=g(r,st,env,d,n) if r.random()<.93 else ''
    k=0
    while k<min(len(st),len(want)) and st[k]==want[k]: k+=1
    code+=' drop'*(len(st)-k)
    for ty in want[k:]:
        c=[x for x,t in env if t==ty]; code+=' '+(r.choice(c) if c and r.random()<.7 else D[ty])
    return code,list(want)
# ---- the oracle
def toks(s): return re.findall(r'"[^"]*"|[()\[\]{}]|[^\s()\[\]{}"]+',re.sub('--.*','',s))
def parse(t,i,end):
    o=[]
    while i<len(t) and t[i]!=end:
        if t[i] in '([{': x,j=parse(t,i+1,{'(':')','[':']','{':'}'}[t[i]]); o.append((t[i],x)); i=j+1
        else: o.append(t[i]); i+=1
    return o,i
class P(list): pass
class Env:
    def __init__(s,up): s.v={}; s.up=up
    def get(s,n):
        while s:
            if n in s.v: return s.v[n]
            s=s.up
PRE=open(HERE+'/pile.c').read(); PRE=PRE[PRE.index('PRELUDE ='):]; PRE=PRE[:PRE.index(';\nstatic char *slurp')]
PRE=''.join(m.replace('\\n','\n').replace('\\"','"') for m in re.findall(r'^    "((?:[^"\\]|\\.)*)"',PRE,re.M))
def fin(v): return tuple(v) if isinstance(v,P) else {k:fin(x) for k,x in v.items()} if isinstance(v,dict) else v
def run(code,st,env,out,fuel):
    i=0; n=len(code)
    def call(b): run(b[0],st,Env(b[1]),out,fuel)
    while i<n:
        c=code[i]; i+=1; fuel[0]-=1
        if fuel[0]<0: raise TimeoutError
        if isinstance(c,tuple):
            if c[0]=='(':
                if i+1<n and code[i+1]=='let' and isinstance(code[i],str) and code[i][0]=="'": env.v[code[i][1:]]=('W',c[1],env); i+=2; continue
                st.append((c[1],env))
            elif c[0]=='[':
                if i+1<n and isinstance(code[i],tuple) and code[i+1]=='effect': i+=2; st.pop(); continue
                s=[]; run(c[1],s,env,out,fuel); st.append(tuple(s))
            elif i<n and code[i]=='case':
                i+=1; tag,v=st.pop(); cl=c[1]; d={cl[k][1:]:cl[k+1][1] for k in range(0,len(cl),2)}; st.append(v); call((d[tag],env))
            else:
                s=[]; run(c[1],s,env,out,fuel); st.append({s[k][1:]:s[k+1] for k in range(0,len(s),2)})
        elif c[0]=='"': st.append(tuple(c[1:-1].encode()))
        elif c[0]=="'":
            w=code[i] if i<n else ''
            if w=='let': env.v[c[1:]]=('V',st.pop()); i+=1
            elif w=='at': st.append(st.pop()[c[1:]]); i+=1
            elif w=='tag': st.append((c[1:],st.pop())); i+=1
            elif w=='edit': b=st.pop(); q=st.pop(); st.append(q[c[1:]]); call(b); v=st.pop(); q=dict(q); q[c[1:]]=v; st.append(q); i+=1
            else: st.append(c)
        elif re.match(r'-?\d+$',c): st.append(int(c))
        else:
            if c=='pile': st.append(P())
            elif c=='swap': st[-1],st[-2]=st[-2],st[-1]
            elif c=='apply': call(st.pop())
            elif c=='dip': b=st.pop(); x=st.pop(); call(b); st.append(x)
            elif c=='if': e=st.pop(); t=st.pop(); call(t if st.pop() else e)
            elif c=='while':
                b=st.pop(); q=st.pop()
                while True:
                    call(q)
                    if not st.pop(): break
                    call(b)
            elif c=='build': b=st.pop(); call(b); st.append(fin(st.pop()))
            elif c=='push': v=st.pop(); st[-1].append(v)
            elif c=='pop': p=st[-1]; st.append(('ok',p.pop()) if p else ('no',{}))
            elif c=='len': st.append(len(st[-1]))
            elif c=='get': k=st.pop(); p=st[-1]; st.append(('ok',p[k]) if 0<=k<len(p) else ('no',{}))
            elif c=='set': k=st.pop(); v=st.pop(); p=st[-1]; ok=0<=k<len(p); 
            elif c=='each':
                b=st.pop()
                for x in st.pop(): st.append(x); call(b)
            elif c=='slice': b=st.pop(); a=st.pop(); st.append(st.pop()[a:b])
            elif c=='print': out.append(sh(st.pop()))
            elif c in ('plus','sub','mul','band','lt','eq','div','mod'):
                b=st.pop(); a=st.pop(); st.append({'plus':lambda:a+b,'sub':lambda:a-b,'mul':lambda:a*b,'band':lambda:a&b,'lt':lambda:int(a<b),'eq':lambda:int(a==b),'div':lambda:a//b,'mod':lambda:a%b}[c]())
            elif c=='effect': pass
            else:
                b=env.get(c); assert b,c
                if b[0]=='V': st.append(b[1])
                else: run(b[1],st,Env(b[2]),out,fuel)
            if c=='set':
                if ok: p[k]=v
                st.append(('ok' if ok else 'no',{}))
def sh(v):
    if isinstance(v,int): return [v]
    if isinstance(v,dict): return [sh(v[k]) for k in sorted(v)]
    return [sh(x) for x in v]
def flat(x): return ' '.join(re.findall(r'-?\d+|\[|\]',str(x)))
def one(seed):
    r=random.Random(seed); NAMES.n=0; st=[]; env=[]
    body=g(r,st,env,4,7)
    pr=' '.join('print' for _ in st)+' '+' '.join(x+' print' for x,_ in env)
    code=WORDS+body+' '+pr
    if len(code)>60000: return 'skip'
    o=[]
    try: run(parse(toks(PRE+code),0,None)[0],[],Env(None),o,[300000])
    except (TimeoutError,RecursionError): return 'skip'
    res=[]
    for b in BINS:
        p=subprocess.run([b],input=code,capture_output=True,text=True,errors='replace',timeout=60); res.append((p.returncode,p.stdout,p.stderr))
    if res[0][0]!=0 or res[1][0]!=0 or res[1][2]: return ('FAIL',seed,res[0][2][:300],res[1][2][:300],code)
    if res[0][1]!=res[1][1]: return ('BUILDS',seed,'','',code)
    want=[flat(x) for x in o]; got=res[0][1].split('\n')[:-1]
    # the program prints strings as text only when the type is str, so compare what prints as numbers
    if '"' not in res[0][1]:
        norm=[flat(re.sub(r"'\w+ ",'',re.sub(r"\{'b (.*?) 'a (-?\d+)\}",r'\2 \1',l))) for l in got]
        want2=[re.sub(r'[\[\]]','',w).split() for w in want]; got2=[re.sub(r'[\[\]]','',w).split() for w in norm]
        if want2!=got2: return ('ORACLE',seed,str(want2)[:300],str(got2)[:300],code)
        return 'checked'
    return 'builds agree'

# ---- refusals: a program and what its message holds, or None for one that runs
C=[ # (program, text the refusal must hold)
("pile 'p let","one owner"),("pile dup","one owner"),("pile drop","one owner"),("pile 1 push","still open"),
("pile (drop pile) build","still open"),("(pile) 'mk let mk (1 push) build print",None),
("pile (pile (1 push swap) build drop) build","still open"),("pile (pile (2 push) build swap 1 push) build print print",None),
("[1 2] 3 push","finished"),("[1 2] pop","finished"),("[1 2] 5 0 set","finished"),
("pile ([1] push (1 push) push) build","expected"),("pile (pile push) build","one owner"),
("pile (1 push \"a\" push) build","expected"),
("0 (dup 3 lt) (pile swap 1 plus) while","still open"),("1 (pile) () if","still open"),
("{'a pile} 'a at","one owner"),("{'a pile} (1 'a at) build","expected"),
("(1 push) 'p1 let [1] p1","finished"),
("'f [int] [int] effect (pile (1 push 2 f push) build drop) 'f let 1 f","while a pile is open"),
("'f [int pile int pile] [int pile int pile] effect (swap) 'f let","order"),
("'f [int pile] [] effect (drop) 'f let","takes 1 piles"),
("'f [int] [int] effect (1 plus f) 'f let 1 f","too deep"),
("(f) 'f let","not defined"),("'f ['a] ['a] effect (1 plus) 'f let","expected"),
("1 (dup) 'd2 let d2 plus print",None),("1 ((1 plus)) ((2 plus)) if 5 swap apply print","known"),
("{'a 0 'b 0 'c 0 'd 0 'e 0 'f 0 'g 0 'h 0 'i 0 'j 0 'k 0 'l 0 'm 0 'n 0 'o 0 'p 0} 'wide let pile (0 (1 1 eq) (swap wide push swap) while drop) build","512 MB"),
("('x let x x) 'k let pile k","one owner"),("{'ok pile} (drop) build","one owner"),
("5 'no tag {'ok (drop 1)} case","expected"),("1 0 div print","div"),("[1 2 3] 2 5 slice","slice"),
("{'a pile 'b pile} ((swap) 'a edit) build","its body takes"),
("'f [int] [int] effect ('n let 'g [int] [int] effect (n plus) 'g let 1 g) 'f let 5 f print","pass it in"),
("[1 2] ('i let 'f [int] [int] effect 5 f print [i i] 'k let (k sum plus) 'f let) each","before its body"),
("'f [int] [int] effect [1 2] 'k let (k sum plus) 'f let 5 f print","before 'f's effect"),
("[] 'g let 'f ['a] [] effect ('x let g [x] cat drop) 'f let","caller"),
("99999999999999999999 print","64 bits"),
("300 itob print","not a byte"),("'f [{'a int 'b {'c int pile 'd str}}] [{'a int 'b {'c int pile 'd str}}] effect () 'f let {'a 1 'b {'c pile 'd 5}} f","in 'b: in 'd: "),("[72] say","it takes"),("'x [int int] type 'f [x] [x] effect","more than one type"),("'x [x list] type 'f [x] [x] effect","not a type"),("'x [int] type x","is a type"),
("1 {(1) (2)} if","then an (else)"),("pile (65 push) build say","it takes"),("1 'case let","already defined"),("1 0 div print","line 1"),
("("*5000,"deep"),("(pile) (apply) 'g let g","still open"),
("pile pile (swap) build","same pile"),("[] 'e let e len print e print",None),("\"a\" \"b\" cat \"ab\" eq print",None),
("pile ([1 2] push [3] push) build ('q let q sum) map print",None),
("{'a 1 'b {'c [1 2] 'd 2.5}} 'b at 'c at 1 get must print drop",None),
]

# programs that once went wrong, and what they print
RUNS = [
("5 (drop [1 2] 0) (drop 3) while [7 8 9] drop print", "[1 2]\n"),
("5 (drop [1 2] 0) (drop 3) while print", "[1 2]\n"),
("[none none] 'g let 'second ['a list] ['a] effect (1 get must nip) 'second let 'f [int] [int] effect (g ({'ok (plus) 'no (drop)} case) each) 'f let g second print 1 f print", "{} 'no\n1\n"),
("5 'a tag 'g let 'wrap ['a] ['a list] effect ('x let [x x]) 'wrap let 'f [int] [int] effect (g {'a (plus) 'b ('r let r 'x at r 'y at plus plus)} case) 'f let g wrap ({'a (print) 'b (drop 777 print)} case) each 1 f print", "5\n5\n6\n"),
("[] 'e let 'f [int] [int] effect (e len nip plus) 'f let 1 f print e print", "1\n[]\n"),
("{'a 0 'b 0 'c 0 'd 0 'e 0 'f 0 'g 0 'h 0 'i 0 'j 0 'k 0 'l 0 'm 0 'n 0 'o 0 'p 0} 'wide let (pile) 'mk let 0 (dup 5000 lt) (mk (0 (dup 1000 lt) (swap wide push swap 1 plus) while drop) build drop 1 plus) while print", "5000\n"),
("[1 1 (2) (\"b\" fail) if] print", "[1 2]\n"),
("'p ['a] [] effect (print) 'p let \"ab\" p [65 66] p", "ab\n[65 66]\n"),
("([1 2 3 4 5 6 7 8] drop) 'a let a (pile 5 push 6 push) 'mk let mk (7 push) build print", "[5 6 7]\n"),
("pile (4 push 5 push len push) build print", "[4 5 2]\n"),
("'pt [{'x int 'y int}] type 'far [pt list] [int] effect (0 swap ('x at max) each) 'far let [{'x 3 'y 1} {'x 7 'y 2}] far print", "7\n"),
("pile ([104 105 10] ('i let i itob push) each 33 itob 1 set print) build dup write len print 0 get must btoi print print", "{} 'ok\nh!\n3\n104\nh!\n\n"),
("[1 5 9] ('n let {(n 3 lt) (\"small\") (n 6 lt) (\"mid\") (\"big\")} if say) each", "small\nmid\nbig\n"),
("{} 'a tag 'z let [z 1 'b tag 2 'c tag 3 'd tag {} 'e tag 6 'f tag] ({'a (drop 10) 'c (20 plus) 'd (30 plus) 'e (drop 40) '_ (0)} case print) each", "10\n0\n22\n33\n40\n0\n"),
("7 {'n 1 'xs pile 'm 2} ((len swap) 'xs edit swap 'k let (k push 9 push) 'xs edit (5 plus) 'n edit ('v let v v) 'm edit (plus) dip) build print print", "{'xs [0 9] 'n 6 'm 2}\n9\n"),
]
def runs(c):
    for b in BINS:
        r = subprocess.run([b], input=c[0], capture_output=True, text=True, timeout=60)
        if (r.returncode, r.stdout, r.stderr) != (0, c[1], ""): return f"{c[0]}\n  wanted {c[1]!r}, got {(r.stdout + r.stderr)[:400]!r}"
def refusal(c):
    r = subprocess.run([BINS[1]], input=c[0], capture_output=True, text=True, timeout=60)
    e = r.stdout + r.stderr
    ok = r.returncode == 0 and not r.stderr if c[1] is None else r.returncode == 1 and c[1] in e and "runtime error" not in e and "a bug" not in e
    return None if ok else f"{c[0]}\n  wanted {c[1]!r}, got {e[:400]}"
DOC = '{"a":[1,2.5,-3e2,{"b":"x\\n\\u20ac\\ud83d\\ude00"}],"c":null,"d":[]}'
# prototype/lua.slap against the cases of examples/lua.slap. The cases that draw are left out: the port has no screen.
def lua(c):
    path, want, code, b = c
    r = subprocess.run([b, path], stdin=open(HERE + "/lua.slap"), capture_output=True, timeout=60)
    out = r.stdout if code == 0 else r.stderr
    if r.returncode != code or (out != want.encode() if code == 0 else want.encode() not in out): return f"lua {os.path.basename(path)}: wanted {want[-300:]!r}, got exit {r.returncode} {out[-300:]!r} {r.stderr[-300:]!r}"
def lua_cases():
    cases, tests = {}, os.path.join(HERE, "..", "tests")
    for n in ast.parse(open(tests + "/run_lua.py").read()).body:
        if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") in ("PICO8", "ERRORS"): exec(compile(ast.Module([n], []), "run_lua.py", "exec"), cases)
    def write(name, text):
        with open(f"{TMP}/{name}.lua", "w") as f: f.write(text)
        return f"{TMP}/{name}.lua"
    draws = re.compile(r"pset|pget|fset|fget|spr\(|mget|mset|camera")
    kept = [c for c in cases["PICO8"] if not draws.search(c[1])]
    p8 = write("pico8", "\n".join(f"print('#{i}')\ndo\n{t}\nend" for i, (_, t, _) in enumerate(kept))), "".join(f"#{i}\n{w}" for i, (_, _, w) in enumerate(kept))
    both = [(f, subprocess.run(["lua", f], capture_output=True, text=True, check=True).stdout) for f in sorted(glob.glob(tests + "/lua/*.lua"))] + [p8]
    errors = sorted(cases["ERRORS"], key=lambda c: c[0] != "string bytes")  # the slowest first
    return [(write("error-" + name.replace(" ", "-"), text), want, 1, BINS[0]) for name, text, want in errors] + [(*c, 0, b) for c in both for b in BINS]
def program(c):
    name, args, want = c
    out = [subprocess.run([b, *args], stdin=open(f"{HERE}/{name}.slap"), capture_output=True, text=True, timeout=60) for b in BINS]
    for r in out:
        if r.returncode or r.stderr or want not in r.stdout: return f"{name}: wanted {want!r}, got {(r.stdout + r.stderr)[:600]}"
def main():
    builds = [subprocess.Popen(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", *f, "-o", b, HERE + "/pile.c", "-lm"]) for f, b in ((["-O1"], BINS[0]), (["-g", "-O1", "-fsanitize=address,undefined", "-DPOISON"], BINS[1]))]
    if any(b.wait() for b in builds): sys.exit("prototype: pile.c does not compile")
    with open(TMP + "/ok.json", "w") as f: f.write(DOC)
    with open(TMP + "/bad.json", "w") as f: f.write('[1,2,]')
    first, last = (int(a) for a in sys.argv[1:3]) if len(sys.argv) > 2 else (0, 30)
    progs = [("sieve", [], "[2 3 5 7 11 13 17 19 23 29 31 37 41 43 47]"), ("dict", [], "49995000"), ("loop", [], "'frame 50000"), ("json", [TMP + "/ok.json", "p"], "x\n€😀"), ("json", [TMP + "/bad.json"], "bad byte at\n5")]
    luas = lua_cases()
    with ThreadPoolExecutor(8) as ex:
        bad = [b for m in [ex.map(lua, luas), ex.map(program, progs), ex.map(refusal, C), ex.map(runs, RUNS)] for b in m if b]
        done = 0
        for r in ex.map(one, range(first, last)):
            done += r == 'checked'
            if isinstance(r, tuple): bad.append("random program %d: %s\n%s\n%s\n%s" % (r[1], r[0], r[2], r[3], r[4]))
    for b in bad: print(b)
    print(f"prototype: {len(progs)} programs, {len(C)} refusals, {len(RUNS)} runs, {len(luas)} lua runs, {done} random programs, {len(bad)} failed")
    sys.exit(bool(bad))
main()
