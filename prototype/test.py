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
PRE=open(HERE+'/pile.c').read()
PRIMS=re.findall(r'"([^"]*)"',PRE[PRE.index('prim_names[] = {'):PRE.index('NULL };')])
PRE=PRE[PRE.index('PRELUDE ='):];PRE=PRE[:PRE.index(';\nstatic char *slurp')]
PRE=''.join(m.replace('\\n','\n').replace('\\"','"') for m in re.findall(r'^    "((?:[^"\\]|\\.)*)"',PRE,re.M))
# types: 'i','y','f','u' ; ('L',t) ; ('R',((n,t),..)) ; ('P',t,id) ; ('T',((n,t),..))
S=('L','y'); LI=('L','i')
R1=('R',(('a','i'),('b',S))); R2=('R',(('o',S),)); R3=('R',(('v','y'),('w',R1),('k','u')))
R0=('R',(('z','u'),)); 
def opt(t): return ('T',(('ok',t),('no','u')))
V6=('T',(('t1','i'),('t2',S),('t3','u'),('t4','y'),('t5',R1),('t6',LI)))
FIN=['i','i','y',S,S,LI,'u',R1,R2,R3,R0,('L',S),('L','u'),('L',R1),V6,('L',V6),'f',opt('y')]
def haspile(t):
    if isinstance(t,str): return False
    if t[0]=='P': return True
    if t[0]=='L': return False
    return any(haspile(x) for _,x in t[1])
def tstr(t):
    if t=='i':return 'int'
    if t=='y':return 'byte'
    if t=='f':return 'float'
    if t=='u':return '{}'
    if t[0]=='L': return 'str' if t[1]=='y' else tstr(t[1])+' list'
    if t[0]=='P': return tstr(t[1])+' pile'
    s='{'+' '.join("'%s %s"%(n,tstr(x)) for n,x in t[1])+'}'
    return s+(' either' if t[0]=='T' else '')
class G:
    def __init__(s,seed): s.r=random.Random(seed); s.n=0; s.words=[]
    def name(s): s.n+=1; return 'n%d'%s.n
    def lit(s,t,env,d=2):
        r=s.r; c=[x for x,u in env if u==t]
        if c and r.random()<.5: return r.choice(c)
        if t=='i': return str(r.choice([0,1,2,3,7,255,-1,100,r.randint(0,300)]))
        if t=='y': return r.choice(['0','255',str(r.randint(35,255)),'65'])+' itob'
        if t=='f': return r.choice(['0.5','1.5','-2.25'])
        if t=='u': return '{}'
        if t==S and r.random()<.7: return '"'+''.join(r.choice('abcde fghij') for _ in range(r.choice([0,1,2,3,7,8,9,13])))+'"'
        if t[0]=='L':
            k=r.choice([0,1,2,3]) if d>0 else 1
            if k==0: # an empty list whose type is known
                if t==S: return '""'
                k=1
            return '['+' '.join(s.lit(t[1],env,d-1) for _ in range(k))+']'
        if t[0]=='R':
            f=list(t[1]); r.shuffle(f)
            return '{'+' '.join("'%s %s"%(n,s.lit(x,env,d-1)) for n,x in f)+'}'
        if t[0]=='T': n,x=r.choice(t[1]); return s.lit(x,env,d-1)+" '%s tag"%n
        raise 0
    def mkpile(s,t):
        s.n+=1; return ('P',t,s.n)
    def state(s,d):
        """a record type with piles, and its literal"""
        r=s.r; k=r.randint(1,5); f=[]; lits=[]
        for nm in r.sample(['p1','p2','p3','x','y','c','q','g','h'],k):
            c=r.random()
            if c<.5: e=r.choice(['i','y','y','u',S,LI,R1,V6,'f']); f.append((nm,s.mkpile(e))); lits.append("'%s pile"%nm)
            elif c<.65 and d>0: t,l=s.state(d-1); f.append((nm,t)); lits.append("'%s %s"%(nm,l))
            else: t=r.choice(FIN); f.append((nm,t)); lits.append("'%s %s"%(nm,s.lit(t,[])))
        return ('R',tuple(f)),'{'+' '.join(lits)+'}'
    def bal(s,st,env,d,n,want):
        r=s.r; env=list(env); st=list(st); code=s.g(st,env,d,n) if r.random()<.9 else ''
        k=0
        while k<min(len(st),len(want)) and st[k]==want[k]: k+=1
        # what must go may hold a pile that want also holds deeper: then give up
        rest=st[k:]; w=want[k:]
        if any(haspile(t) for t in rest) or any(haspile(t) for t in w):
            if len(rest) and len(w) and haspile(w[-1]) and rest[-1]==w[-1] and not any(haspile(t) for t in rest[:-1]) and not any(haspile(t) for t in w[:-1]):
                inner=' drop'*(len(rest)-1)+''.join(' '+s.lit(t,env) for t in w[:-1])
                return code+' (%s) dip'%inner
            return None
        return code+' drop'*len(rest)+''.join(' '+s.lit(t,env) for t in w)
    def g(s,st,env,d,n):
        out=[]; r=s.r
        for _ in range(r.randint(1,n)):
            for _try in range(12):
                x=s.step(st,env,d)
                if x is not None: out.append(x); break
        return ' '.join(out)
    def step(s,st,env,d):
        r=s.r; t=st[-1] if st else None; u=st[-2] if len(st)>1 else None; c=r.random()
        def rep(k,new,code):
            if k: del st[-k:]
            st.extend(new); return code
        if t is None or c<.10:
            ty=r.choice(FIN); return rep(0,[ty],s.lit(ty,env))
        if c<.15 and u is not None: return rep(2,[t,u],'swap')
        if c<.19 and u is not None and not haspile(u): return rep(0,[u],'over')
        if d>0 and c<.40:
            k=r.randrange(9)
            if k==0:
                e=r.choice(['i','y',S,'u',R1,V6]); want=list(st); b=s.bal(st+[e],env,d-1,3,want)
                if b is None: return
                return s.lit(('L',e),env)+' (%s) each'%b
            if k==1:
                x=s.name(); b=s.bal(st,env+[(x,'i')],d-1,3,list(st))
                if b is None: return
                return "%d (dup 0 gt) ('%s let %s %s 1 sub) while drop"%(r.randint(0,3),x,b,x)
            if k==2 or k==3:
                ty=r.choice(FIN); w=st+([ty] if r.random()<.7 else []); m=r.choice([2,2,3,4]); bs=[s.bal(st,env,d-1,3,w) for _ in range(m)]
                if None in bs: return
                st[:]=w; tests=[s.lit('i',env)+' 1 band' for _ in range(m)]
                if m==2: return '%s (%s) (%s) if'%(tests[0],*bs)
                return '{'+' '.join('(%s) (%s)'%(tests[i],bs[i]) for i in range(m-1))+' (%s)} if'%bs[-1]
            if k==4 and u is not None:
                top=st[-1]; w=st[:-1]+([r.choice(FIN)] if r.random()<.3 else []); b=s.bal(st[:-1],env,d-1,3,w)
                if b is None: return
                st[:]=w+[top]; return '(%s) dip'%b
            if k in(5,6):
                if r.random()<.3: e=r.choice(['i','y',S,R1,'u',V6]); T=s.mkpile(e); l='pile'
                else: T,l=s.state(1)
                if not haspile(T): return
                w=list(st)
                if r.random()<.2: w.append(r.choice(FIN))
                b=s.bal(st+[T],env,d-1,6,w+[T])
                if b is None: return
                def fin(t): return t if isinstance(t,str) or t[0] in 'LT' else ('L',t[1]) if t[0]=='P' else ('R',tuple((a,fin(x)) for a,x in t[1]))
                st[:]=w+[fin(T)]; return l+' (%s) build'%b
            if k==7:
                return s.casev(st,env,d,None)
            if k==8 and s.words:
                W=r.choice(s.words); nm,tin,tout=W
                b=' '.join(s.lit(x,env) for x in tin); st.extend(tout); return b+' '+nm
            return
        if t=='i':
            k=r.randrange(5)
            if k==0 and u=='i': return rep(2,['i'],r.choice(['plus 1023 band','sub 1023 band','lt','bxor','eq']))
            if k==1: return rep(1,['y'],'127 band 128 bor itob')
            if k==2: return r.choice(['1 plus 1023 band','3 mul 1023 band','dup drop'])
            if k==3: return rep(1,['f'],'itof')
        if t=='y' and c<.7: return rep(1,['i'],'btoi') if r.random()<.6 else rep(1,[S],"'%s let pile (%s push) build"%((x:=s.name()),x))
        if isinstance(t,tuple):
            if t[0]=='R' and c<.93:
                nm,ft=r.choice(t[1])
                if haspile(t) or r.random()<.7:
                    if d<0: return
                    below=st[:-1]
                    if haspile(ft): nt=ft
                    else: nt=ft if r.random()<.7 else r.choice(FIN)
                    ex=[r.choice(FIN) for _ in range(r.choice([0,0,1,1,2,3]))]
                    b=s.bal(below+[ft],env,d-1,4,below+ex+[nt])
                    if b is None: return
                    if '%' in b: b=b
                    if haspile(t) and nt!=ft: pass
                    # drop the old field when the body replaced it is bal's work
                    st[:]=below+ex+[('R',tuple((a,nt if a==nm else x) for a,x in t[1]))]
                    e="(%s) '%s edit"%(b,nm)
                    if ex and r.random()<.7: z=st.pop(); y=st.pop(); st+=[z,y]; e+=' swap'
                    return e
                return rep(1,[ft],"'%s at"%nm)
            if t[0]=='L':
                k=r.randrange(9); e=t[1]
                if k==0: return rep(1,['i'],'len nip')
                if k==1: return rep(1,[opt(e)],'%s get nip'%s.lit('i',env))
                if k==2: return 'reverse'
                if k==3 and u==t: return rep(2,[t],'cat')
                if k==4 and u==t: return rep(2,['i'],'eq')
                if k in(5,6):
                    if isinstance(u,tuple) and u[0]=='P' and u[1]==e: return rep(1,[],'(push) each')
                    x=s.name(); return "'%s let pile (%s %s (push) each %s (push) each) build"%(x,r.choice(['',s.lit(e,env)+' push']),x,x)
                if k==7: return 'dup len nip 2 div 0 swap slice'
                if k in(1,2,8) and e[0]=='R' and r.random()<.6: nm,ft=r.choice(e[1]); return rep(1,[('L',ft)],"('%s at) map dup print"%nm)
                if k==8 and d>0:
                    e2=r.choice(FIN); b=s.bal([e],env,d-1,2,[e2])
                    if b is None: return
                    return rep(1,[('L',e2)],'(%s) map'%b)
            if t[0]=='P':
                e=t[1]; k=r.randrange(8)
                if k<=2: return s.lit(e,env)+' push'
                if k==3: return s.lit(('L',e),env)+' (push) each'
                if k==4: return rep(0,[opt(e)],'pop')
                if k==5: return rep(0,[opt(e)],s.lit('i',env)+' 7 band get')
                if k==6: return rep(0,[opt('u')],s.lit(e,env)+' '+s.lit('i',env)+' 7 band set')
                if k==7: return rep(0,['i'],'len')
            if t[0]=='T' and c<.9: return s.casev(st,env,d,t)
        if not haspile(t):
            if c>.8 and r.random()<.6: x=s.name(); st.pop(); env.append((x,t)); return "'%s let"%x
            k=r.randrange(4)
            if k==0: return rep(1,[],'print')
            if k==1: return rep(0,[t],'dup')
            if k==2 and u==t: return rep(2,['i'],'eq')
            if k==3: return rep(1,[],'drop')
    def casev(s,st,env,d,t):
        r=s.r; pre=''
        if t is None: t=V6; pre=s.lit(V6,env)+' '; under=list(st)
        else: under=st[:-1]
        w=under+([r.choice(FIN)] if r.random()<.6 else []); cl=list(t[1]); r.shuffle(cl); o=[]; 
        dflt=len(cl)>2 and r.random()<.4
        for i,(n,x) in enumerate(cl):
            if dflt and i>=len(cl)-2:
                b=s.bal(under,env,d-1,2,w)
                if b is None: return
                o.append("'_ (%s)"%b); break
            b=s.bal(under+[x],env,d-1,2,w)
            if b is None: return
            o.append("'%s (%s)"%(n,b))
        st[:]=w; return pre+'{'+' '.join(o)+'} case'
    def program(s):
        r=s.r; o=[]
        for i in range(r.randint(0,3)):
            tin=[r.choice(FIN) for _ in range(r.randint(0,3))]; tout=[r.choice(FIN) for _ in range(r.randint(0,2))]; nm='w%d'%i
            b=s.bal(tin,[],3,5,tout)
            if b is None: continue
            if r.random()<.6: o.append("'ty%d [%s] type '%s [%s] [%s] effect"%(i,tstr(tin[0]) if tin else 'int',nm,' '.join(['ty%d'%i]*(len(tin)>0)+[tstr(x) for x in tin[1:]]),' '.join(map(tstr,tout))))
            o.append("(%s) '%s let"%(b,nm)); s.words.append((nm,tin,tout))
        # a word on a state with piles, that calls itself
        T,l=s.state(1)
        if haspile(T) and r.random()<.7:
            b=s.bal(['i',T],[('m','i')],3,4,['i',T]); b2=s.bal(['i',T],[('m','i')],3,3,['i',T])
            if b and b2:
                o.append("'st [%s] type 'rec [int st int] [int st] effect ('m let %s m 0 gt (m 1 sub rec) () if %s) 'rec let"%(tstr(T),b,b2))
                o.append("5 %s (%d rec) build print print"%(l,r.randint(0,3)))
        st=[]; env=[]; o.append(s.g(st,env,4,9)); o.append(' '.join('print' for _ in st)); o.append(' '.join(x+' print' for x,_ in env))
        return '\n'.join(o)
# ---- an interpreter that never frees
def toks(x): return re.findall(r'"[^"]*"|[()\[\]{}]|[^\s()\[\]{}"]+',re.sub(r'--.*','',x))
def parse(t,i,end):
    o=[]
    while i<len(t) and t[i]!=end:
        if t[i] in '([{': x,j=parse(t,i+1,{'(':')','[':']','{':'}'}[t[i]]); o.append((t[i],x)); i=j+1
        else: o.append(t[i]); i+=1
    return o,i
class P(list): pass
class Y(int): pass
class St(str): pass
class Str(tuple): pass
class Env:
    def __init__(s,up): s.v={}; s.up=up
    def get(s,n):
        while s:
            if n in s.v: return s.v[n]
            s=s.up
def fin(v): return tuple(v) if isinstance(v,P) else {k:fin(x) for k,x in v.items()} if isinstance(v,dict) else v
class Tag:
    def __init__(s,t,v): s.t=t; s.v=v
    def __eq__(s,o): return s.t==o.t and s.v==o.v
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
                if i<n and code[i]=='type': i+=1; st.pop(); continue
                s=[]; run(c[1],s,env,out,fuel); st.append(tuple(s))
            elif i<n and code[i]=='case':
                i+=1; t=st.pop(); cl=c[1]; d={cl[k][1:]:cl[k+1][1] for k in range(0,len(cl),2)}
                if t.t in d: st.append(t.v); call((d[t.t],env))
                else: call((d['_'],env))
            elif i<n and code[i]=='if':
                i+=1; cl=c[1]
                for k in range(0,len(cl)-1,2):
                    call((cl[k][1],env))
                    if st.pop(): call((cl[k+1][1],env)); break
                else: call((cl[-1][1],env))
            else:
                s=[]; run(c[1],s,env,out,fuel); st.append({s[k][1:]:s[k+1] for k in range(0,len(s),2)})
        elif c[0]=='"': st.append(tuple(Y(b) for b in c[1:-1].encode()))
        elif c[0]=="'":
            w=code[i] if i<n else ''
            if w=='let': env.v[c[1:]]=('V',st.pop()); i+=1
            elif w=='at': st.append(st.pop()[c[1:]]); i+=1
            elif w=='tag': st.append(Tag(c[1:],st.pop())); i+=1
            elif w=='edit': b=st.pop(); q=st.pop(); st.append(q[c[1:]]); call(b); v=st.pop(); q=dict(q); q[c[1:]]=v; st.append(q); i+=1
            else: st.append(St(c))
        elif re.match(r'-?\d+$',c): st.append(int(c))
        elif re.match(r'-?\d+\.\d+$',c): st.append(float(c))
        elif c=='pile': st.append(P())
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
        elif c=='pop': p=st[-1]; st.append(Tag('ok',p.pop()) if p else Tag('no',{}))
        elif c=='len': st.append(len(st[-1]))
        elif c=='get': k=st.pop(); p=st[-1]; st.append(Tag('ok',p[k]) if 0<=k<len(p) else Tag('no',{}))
        elif c=='set':
            k=st.pop(); v=st.pop(); p=st[-1]
            if 0<=k<len(p): p[k]=v; st.append(Tag('ok',{}))
            else: st.append(Tag('no',{}))
        elif c=='each':
            b=st.pop()
            for x in st.pop(): st.append(x); call(b)
        elif c=='slice': b=st.pop(); a=st.pop(); st.append(st.pop()[a:b])
        elif c=='print': out.append(sh(st.pop(),0))
        elif c=='itob': st.append(Y(st.pop()))
        elif c=='btoi': st.append(int(st.pop()))
        elif c=='itof': st.append(float(st.pop()))
        elif c in ('bor','plus','sub','mul','band','lt','eq','div','bxor'):
            b=st.pop(); a=st.pop(); st.append({'plus':lambda:int(a)+b,'sub':lambda:a-b,'mul':lambda:a*b,'band':lambda:a&b,'bor':lambda:a|b,'bxor':lambda:a^b,'lt':lambda:int(a<b),'eq':lambda:int(a==b),'div':lambda:a//b}[c]())
        elif c=='effect': pass
        else:
            b=env.get(c); assert b,c
            if b[0]=='V': st.append(b[1])
            else: run(b[1],st,Env(b[2]),out,fuel)
def sh(v,inn):
    if isinstance(v,float): return '%.17g'%v
    if isinstance(v,int): return '%d'%v
    if isinstance(v,dict): return '{'+' '.join("'%s %s"%(k,sh(v[k],1)) for k in sorted(v,key=lambda k:ORD.o[k]))+'}'
    if isinstance(v,Tag): return sh(v.v,1)+" '"+v.t
    if v and isinstance(v[0],Y): return bytes(v).decode('latin1') if not inn else '"'+bytes(v).decode('latin1')+'"'
    return '['+' '.join(sh(x,1) for x in v)+']'
ORD=threading.local()
def oracle(code):
    t=toks(PRE)+toks(code); o={}
    for x in PRIMS+[y.lstrip("'") if y[0]=="'" else y for y in t if y[0]!='"' and not re.match(r'-?\d',y) and y not in '()[]{}']: o.setdefault(x,len(o))
    ORD.o=o; out=[]; run(parse(t,0,None)[0],[],Env(None),out,[200000]); return '\n'.join(out)+('\n' if out else '')
def one(seed):
    code=G(seed).program()
    if len(code)>40000: return 'skip'
    try: want=oracle(code)
    except (TimeoutError,RecursionError): return 'skip'
    res=[]
    for b in BINS: p=subprocess.run([b],input=code.encode(),capture_output=True,timeout=60); res.append((p.returncode,p.stdout.decode('latin1'),p.stderr.decode('latin1')))
    if res[0]!=res[1]: return ('BUILDS',seed,str(res[0])[-300:],str(res[1])[-300:],code)
    if res[0][0]: return ('REFUSED',seed,res[0][2][:300],'',code)
    # an empty list of bytes prints as nothing, or "" inside; the oracle can't tell it from []
    a=res[0][1].replace('""','[]'); w=want
    al=[x or '[]' for x in a.split('\n')]; wl=[x or '[]' for x in w.split('\n')]
    if al!=wl: return ('ORACLE',seed,str([(x,y) for x,y in zip(al,wl) if x!=y][:3]),'',code)
    return 'checked'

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
("300 itob print","not a byte"),("'int [str] type","already a type"),("'f [{'a int 'b {'c int pile 'd str}}] [{'a int 'b {'c int pile 'd str}}] effect () 'f let {'a 1 'b {'c pile 'd 5}} f","in 'b: in 'd: "),("[72] say","it takes"),("'x [int int] type 'f [x] [x] effect","more than one type"),("'x [x list] type 'f [x] [x] effect","not a type"),("'x [int] type x","is a type"),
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
RUNS += [
("[{'x 1 'y 2} {'x 3 'y 4}] 'l let l ('y at) map print l ('y at 4 eq) filter print {'x 1 'y 2} ok ('y at ok) then must print", "[2 4]\n[{'x 3 'y 4}]\n2\n"),
("{'a 1 'b 2 'c 3 'd 4} " + "".join(f"'q{i} let {{'a q{i} 'b q{i} 'c q{i} 'd q{i}}} " for i in range(4)) + "'w let {'n 1 'w w} (5) 'n edit 'n at print print", "5\n1\n"),
("0 (dup 3 lt) (" + "pile (1 push " * 32 + ") build drop " * 32 + "1 plus) while print", "3\n"),
]
# Lua cases of the port's own, with what they print or the error they end in
LUA = [
("clear-and-add", "t={} t.a=1 t.b=2 t.c=3 t.d=4 for k,v in pairs(t) do print(k,v) if v<10 then t[k]=nil t[k..'x']=v+10 end end", "a\t1\nb\t2\nc\t3\nd\t4\nax\t11\nbx\t12\ncx\t13\ndx\t14\n", 0),
("assign-in-parentheses", "x=1 (x)=2 print(x)", "expected a name or a field to assign to, found '('", 1),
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
    return [(write("error-" + name.replace(" ", "-"), text), want, 1, BINS[0]) for name, text, want in errors] + [(*c, 0, b) for c in both for b in BINS] + [(write(name, text), want, code, BINS[0]) for name, text, want, code in LUA] + [(TMP + "/missing.lua", "lua: cannot open " + TMP, 1, BINS[0])]
def program(c):
    name, args, want = c
    out = [subprocess.run([b, *args], stdin=open(f"{HERE}/{name}.slap"), capture_output=True, text=True, timeout=60) for b in BINS]
    for r in out:
        if r.returncode or r.stderr or want not in r.stdout: return f"{name}: wanted {want!r}, got {(r.stdout + r.stderr)[:600]}"
def main():
    builds = [subprocess.Popen(["cc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", *f, "-o", b, HERE + "/pile.c", "-lm"]) for f, b in ((["-O1"], BINS[0]), (["-g", "-O1", "-fsanitize=address,undefined", "-DPOISON"], BINS[1]))]
    with open(TMP + "/ok.json", "w") as f: f.write(DOC)
    with open(TMP + "/bad.json", "w") as f: f.write('[1,2,]')
    first, last = (int(a) for a in sys.argv[1:3]) if len(sys.argv) > 2 else (0, 30)
    progs = [("sieve", [], "[2 3 5 7 11 13 17 19 23 29 31 37 41 43 47]"), ("dict", [], "49995000"), ("loop", [], "'frame 50000"), ("json", [TMP + "/ok.json", "p"], "x\n€😀"), ("json", [TMP + "/bad.json"], "bad byte at\n5")]
    luas = lua_cases()
    def build(i):
        if builds[i].wait(): sys.exit("prototype: pile.c does not compile")
    with ThreadPoolExecutor(8) as ex:
        # the plain build is ready first, and the slowest cases need only that one
        build(0); plain = ex.map(lua, [c for c in luas if c[3] == BINS[0]]); build(1)
        bad = [b for m in [plain, ex.map(lua, [c for c in luas if c[3] == BINS[1]]), ex.map(program, progs), ex.map(refusal, C), ex.map(runs, RUNS)] for b in m if b]
        done = 0
        for r in ex.map(one, range(first, last)):
            done += r == 'checked'
            if isinstance(r, tuple): bad.append("random program %d: %s\n%s\n%s\n%s" % (r[1], r[0], r[2], r[3], r[4]))
    for b in bad: print(b)
    print(f"prototype: {len(progs)} programs, {len(C)} refusals, {len(RUNS)} runs, {len(luas)} lua runs, {done} random programs, {len(bad)} failed")
    sys.exit(bool(bad))
main()
