"""python3 tests/run_slap.py [first last]: the programs, the refusals, Lua, the windows, then random typed programs.
Each runs on a plain build and on an ASan build that overwrites what it releases, and the random ones
also on an interpreter below that never frees anything."""
import ast, atexit, glob, hashlib, itertools, math, os, pty, random, re, resource, shutil, signal, socket, struct, subprocess, sys, tempfile, time, wave
from concurrent.futures import ThreadPoolExecutor

import harness
TMP = tempfile.mkdtemp()
atexit.register(shutil.rmtree, TMP)
with socket.create_server(("127.0.0.1", 0)) as s: PORT = s.getsockname()[1]  # a free one
BINS = (os.path.abspath("slap"), os.path.abspath("slap-asan"))
# On Linux ASan lists each block that is left at exit, which takes minutes: the compiler keeps its tables until the program ends
os.environ["ASAN_OPTIONS"] = "detect_leaks=0"
sys.setrecursionlimit(10000)
import threading
PRE=open('slap.c').read()
PRE=PRE[PRE.index('PRELUDE ='):];PRE=PRE[:PRE.index(';\nstatic void loops')]
PRE=''.join(m.replace('\\n','\n').replace('\\"','"') for m in re.findall(r'^    "((?:[^"\\]|\\.)*)"',PRE,re.M))
# types: 'i','y','f','u' ; ('L',t) list ; ('S',t,n) slots ; ('P',t,id) pile ; ('K',t,id) stack ; ('F',t,id) a ref
# into that pile, 0 once it is built ; ('R',((n,t),..)) record ; ('T',((n,t),..)) either
S=('L','y'); LI=('L','i')
R1=('R',(('a','i'),('b',S))); R2=('R',(('o',S),)); R3=('R',(('v','y'),('w',R1),('k','u')))
R0=('R',(('z','u'),)); 
WORD={'P':'pile','K':'stack'}
REFS=[('F','i',1),('F',('L','y'),1),('F',('L','i'),1)]
def opt(t): return ('T',(('ok',t),('no','u')))
PLACE=('R',(('of','i'),('place','i')))
def at_(t): return ('T',(('ok',t),('no',PLACE)))
V6=('T',(('t1','i'),('t2',S),('t3','u'),('t4','y'),('t5',R1),('t6',LI),('t7',('S','i',3))))
FIN=['i','i','b',('L','b'),('S','b',2),opt('b'),('R',(('a','b'),('b','i'))),'y',S,S,LI,'u',R1,R2,R3,R0,('L',S),('L','u'),('L',R1),V6,('L',V6),'f',opt('y'),('S','i',2),('S','y',3),('S',S,1),('S',R1,2),('S','u',2),('S',('S','i',2),2),('L',('S','f',2))]
def haspile(t):
    if isinstance(t,str): return False
    if t[0] in 'PK': return True
    if t[0] in 'LSF': return False
    return any(haspile(x) for _,x in t[1])
def tstr(t):
    if t=='i':return 'int'
    if t=='y':return 'byte'
    if t=='b':return 'bool'
    if t=='f':return 'float'
    if t=='u':return '{}'
    if t[0]=='L': return 'str' if t[1]=='y' else tstr(t[1])+' list'
    if t[0]=='S': return tstr(t[1])+' %d slots'%t[2]
    if t[0]=='F': return tstr(t[1])+' ref'
    if t[0] in 'PK': return tstr(t[1])+{'P':' pile','K':' stack'}[t[0]]
    s='{'+' '.join("'%s %s"%(n,tstr(x)) for n,x in t[1])+'}'
    return s+(' either' if t[0]=='T' else '')
def ids(t): return set() if isinstance(t,str) or t[0] in 'LSF' else {t[2]} if t[0] in 'PK' else {i for _,x in t[1] for i in ids(x)}
class No(Exception): pass
class G:
    # A pile that is viewed is never changed, and a pile that is changed is never viewed. A loose program breaks
    # these rules, takes a ref into one pile for a ref into any other, and keeps refs from turn to turn. Most are refused.
    def __init__(s,seed,loose=0): s.r=random.Random(seed); s.n=0; s.words=[]; s.viewed=set(); s.changed=set(); s.loose=loose; s.fin=FIN+[opt(F) for F in REFS]*3 if loose else FIN
    def ref(s,e,p): return ('F',e,1 if s.loose else p)
    def name(s): s.n+=1; return 'n%d'%s.n
    def lit(s,t,env,d=2):
        r=s.r; c=[x for x,u in env if u==t]
        if c and r.random()<.5: return r.choice(c)
        if t[0]=='F': raise No
        if t=='i': return str(r.choice([0,1,2,3,7,255,-1,100,r.randint(0,300)]))
        if t=='b': return r.choice(['true','false',s.lit('i',env,d)+' 1 band 0 eq'])
        if t=='y': return r.choice(['0','255',str(r.randint(35,255)),'65'])+' itob'
        if t=='f': return r.choice(['0.5','1.5','-2.25'])
        if t=='u': return '{}'
        if t==S and r.random()<.7: return '"'+''.join(r.choice('abcde fghij') for _ in range(r.choice([0,1,2,3,7,8,9,13])))+'"'
        if t[0]=='L':
            k=r.choice([0,1,2,3]) if d>0 else 1
            if k==0: # an empty list whose type is known
                if t==S: return '""'
                k=1
            return '['+' '.join(s.lit(t[1],env,d-1) for _ in range(k))+'] list'
        if t[0]=='S': return '%d slots'%t[2] if r.random()<.2 else '['+' '.join(s.lit(t[1],env,d-1) for _ in range(t[2]))+']'
        if t[0]=='R':
            f=list(t[1]); r.shuffle(f)
            return s.rec(["'%s %s"%(n,s.lit(x,env,d-1)) for n,x in f])
        if t[0]=='T' and t in [opt(F) for F in REFS]:
            c=[x for x,u in env if u==t[1][0][1]]; return r.choice(c)+' ok' if c else 'none'
        if t[0]=='T': n,x=r.choice(t[1]); return s.lit(x,env,d-1)+" '%s tag"%n
        raise 0
    def rec(s,fields):
        """a record of these fields, some of them added to it"""
        k=s.r.randrange(len(fields)) if fields and s.r.random()<.25 else len(fields); n=[x.split(' ',1) for x in fields[k:]]
        return '{'+' '.join(fields[:k])+'}'+''.join(" %s %s with"%(v,l) for l,v in n)
    def mkpile(s,t):
        s.n+=1; return (s.r.choice('PPK'),t,s.n)
    def state(s,d):
        """a record type with piles, and its literal"""
        r=s.r; k=r.randint(1,5); f=[]; lits=[]
        for nm in r.sample(['p1','p2','p3','x','y','c','q','g','h'],k):
            c=r.random()
            if c<.5: e=r.choice(['i','y','y','u',S,LI,R1,V6,'f']); p=s.mkpile(e); f.append((nm,p)); lits.append("'%s %s"%(nm,WORD[p[0]]))
            elif c<.65 and d>0: t,l=s.state(d-1); f.append((nm,t)); lits.append("'%s %s"%(nm,l))
            else: t=r.choice(s.fin); f.append((nm,t)); lits.append("'%s %s"%(nm,s.lit(t,[])))
        return ('R',tuple(f)),s.rec(lits)
    def bal(s,*a):
        try: return s.bal_(*a)
        except No: return None
    def bal_(s,st,env,d,n,want):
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
                was=st[:],env[:]
                try: x=s.kept(env) if s.loose and s.r.random()<.2 else s.step(st,env,d)
                except No: x=None; st[:],env[:]=was
                if x is not None: out.append(x); break
        return ' '.join(out)
    def kept(s,env):
        """a loop that keeps a ref from turn to turn, into a pile made in the turn or before the loop"""
        r=s.r; e=r.choice(REFS)[1]; old,x=s.name(),s.name(); refs=[]; o=[]; lit=lambda: s.lit(e,env); use=lambda b: "%s {'ok (%s) 'no (drop)} case"%(old,b)
        for _ in range(r.randint(2,6)):
            k=r.randrange(14); q=s.name()
            if k<=2: o.append("%s push count dec ref (fail) else '%s let"%(lit(),q)); refs.append(q)
            elif k==3: o.append("%s push count dec ref (fail) else '%s let"%(lit(),q)); refs.append(q)
            elif k==4: o.append(use(lit()+' swap store'))
            elif k==5: o.append(use("'%s let %s%s %s store"%(q,'%s %s eq drop '%(q,r.choice(refs)) if refs else '',lit(),q)))
            elif k==6 and e!=LI: o.append(use(lit()+(' put-ref' if e=='i' else ' put-str')))
            elif k==7: o.append(use('load print'))
            elif k in(8,9): o.append('view print')
            elif k==10 and refs: o.append('%s %s store'%(lit(),r.choice(refs)))
            elif k==11 and r.random()<.3: o.append('() build print pile')
            elif k>=12 and refs: o.append(r.choice(["%s {'ok () 'no (drop %s)} case %s","%s {'no (drop %s) 'ok ()} case %s"])%(old,r.choice(refs),'load print' if r.random()<.6 else lit()+' swap store'))
        b=' '.join(o); keep=r.choice([old,'none']+[q+' ok' for q in refs]*3); n=r.randint(1,3); inside=r.random()<.6
        turn="pile (%s %s swap) build print"%(b,keep) if inside else b+' '+keep
        loop="none [%s] ('%s let '%s let %s) each drop"%(' '.join('1'*n),x,old,turn) if r.random()<.4 else "none %d (dup 0 gt) ('%s let '%s let %s %s 1 sub) while drop drop"%(n,x,old,turn,x)
        return loop if inside else 'pile (%s) build print'%loop
    def step(s,st,env,d):
        r=s.r; t=st[-1] if st else None; u=st[-2] if len(st)>1 else None; c=r.random()
        def rep(k,new,code):
            if k: del st[-k:]
            st.extend(new); return code
        if t is None or c<.10:
            ty=r.choice(s.fin); return rep(0,[ty],s.lit(ty,env))
        if c<.15 and u is not None: return rep(2,[t,u],'swap')
        if c<.19 and u is not None and not haspile(u): return rep(0,[u],'(dup) dip swap')
        if d>0 and c<.40:
            k=r.randrange(9)
            if k==0:
                e=r.choice(['i','y',S,'u',R1,V6]); want=list(st); b=s.bal(st+[e],env,d-1,3,want)
                if b is None: return
                return s.lit(r.choice([('L',e),('S',e,r.randint(1,3))]),env)+' (%s) each'%b
            if k==1:
                x=s.name(); b=s.bal(st,env+[(x,'i')],d-1,3,list(st))
                if b is None: return
                return "%d (dup 0 gt) ('%s let %s %s 1 sub) while drop"%(r.randint(0,3),x,b,x)
            if k==2 or k==3:
                ty=r.choice(s.fin); w=st+([ty] if r.random()<.7 else []); m=r.choice([2,2,3,4]); bs=[s.bal(st,env,d-1,3,w) for _ in range(m)]
                if None in bs: return
                st[:]=w; tests=[s.lit('b',env) for _ in range(m)]
                if m==2: return '%s (%s) (%s) if'%(tests[0],*bs)
                return '{'+' '.join('(%s) (%s)'%(tests[i],bs[i]) for i in range(m-1))+' (%s)} if'%bs[-1]
            if k==4 and u is not None:
                top=st[-1]; w=st[:-1]+([r.choice(s.fin)] if r.random()<.3 else []); b=s.bal(st[:-1],env,d-1,3,w)
                if b is None: return
                st[:]=w+[top]; return '(%s) dip'%b
            if k in(5,6):
                if r.random()<.3: e=r.choice(['i','y',S,R1,'u',V6]+REFS*3*s.loose); T=s.mkpile(e); l=WORD[T[0]]
                else: T,l=s.state(1)
                if not haspile(T): return
                w=list(st)
                if r.random()<.2: w.append(r.choice(s.fin))
                b=s.bal(st+[T],env,d-1,6,w+[T])
                if b is None: return
                if T[0]=='P' and r.random()<.3: w.append(s.ref(T[1],0)); b+=' %s push count dec ref (fail) else swap'%s.lit(T[1],env)
                def fin(t): return t if isinstance(t,str) or t[0] in 'LTSF' else ('L',t[1]) if t[0] in 'PK' else ('R',tuple((a,fin(x)) for a,x in t[1]))
                st[:]=w+[fin(T)]; return l+' (%s) build'%b
            if k==7:
                return s.casev(st,env,d,None)
            if k==8 and s.words:
                W=r.choice(s.words); nm,tin,tout=W
                b=' '.join(s.lit(x,env) for x in tin); st.extend(tout); return b+' '+nm
            return
        if t=='i':
            k=r.randrange(5)
            if r.random()<.2: return '%d sub %s %s'%(r.randint(0,900),r.choice([7,-7,1,-3,1000]),r.choice(['div','mod']))
            if k==0 and u=='i': return rep(2,['i'],r.choice(['add 1023 band','sub 1023 band','bxor','max','min'])) if r.random()<.6 else rep(2,['b'],r.choice(['lt','eq','ge','le','gt','neq']))
            if k==1: return rep(1,['y'],'127 band 128 bor itob')
            if k==2: return r.choice(['1 add 1023 band','3 mul 1023 band','dup drop'])
            if k==3: return rep(1,['f'],'itof')
            if k==4: return r.choice(['neg','abs'])
        if t=='b' and c<.7: return rep(2,['b'],r.choice(['and','or','eq'])) if u=='b' else rep(1,['i'],'(1) (0) if') if r.random()<.5 else 'not'
        if t=='f' and u=='f' and c<.5: return rep(2,['b'],r.choice(['lt','ge','le','gt'])) if r.random()<.5 else rep(2,['f'],r.choice(['max','min']))
        if t=='f' and c<.7: return r.choice(['neg','abs']) if r.random()<.4 else rep(1,['i'],'float-bits') if r.random()<.6 else 'float-bits bits-float'
        if t=='y' and c<.7: return rep(1,['i'],'btoi') if r.random()<.6 else rep(1,[S],"'%s let pile (%s push) build"%((x:=s.name()),x))
        if isinstance(t,tuple):
            if t[0]=='R' and c<.93:
                nm,ft=r.choice(t[1])
                if r.random()<.2 and not haspile(ft): nt=r.choice(s.fin); return rep(1,[('R',tuple((a,nt if a==nm else x) for a,x in t[1]))],"%s '%s set"%(s.lit(nt,env),nm))
                if r.random()<.1 and not haspile(ft): nt=r.choice(s.fin); return rep(0,[nt],"(%s) '%s ask"%(s.lit(nt,env),nm))
                if r.random()<.2 and haspile(ft) and ft[0] in 'PK': return rep(0,['i'],"(count) '%s ask"%nm)
                if haspile(t) or r.random()<.7:
                    if d<0: return
                    below=st[:-1]
                    if haspile(ft): nt=ft
                    else: nt=ft if r.random()<.7 else r.choice(s.fin)
                    ex=[r.choice(s.fin) for _ in range(r.choice([0,0,1,1,2,3]))]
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
                k=r.randrange(10); e=t[1]
                if k==9 and r.random()<.5: return rep(1,[s.ref(e,0)],"%s ref swap drop {'ok () 'no (drop [%s] list 0 ref (fail) else swap drop)} case"%(s.lit('i',env),s.lit(e,env)))
                if k==9: return rep(1,[e],"%s ref swap drop {'ok (load) 'no (drop %s)} case"%(s.lit('i',env),s.lit(e,env)))
                if k==0: return rep(1,['i'],'len')
                if k==1: return rep(1,[at_(e)],'%s get'%s.lit('i',env))
                if k==2: return 'reverse'
                if k==3 and u==t: return rep(2,[t],'cat')
                if k==4 and u==t: return rep(2,['b'],'eq')
                if k in(5,6):
                    if isinstance(u,tuple) and u[0] in 'PK' and u[1]==e: return rep(1,[],'(push) each')
                    x=s.name(); return "'%s let pile (%s %s append %s append) build"%(x,r.choice(['',s.lit(e,env)+' push']),x,x)
                if k==7: return 'dup len 2 div 0 swap slice'
                if k in(1,2,8) and e[0]=='R' and r.random()<.6: nm,ft=r.choice(e[1]); return rep(1,[('L',ft)],"('%s at) map dup print"%nm)
                if k==8 and d>0:
                    e2=r.choice(s.fin); b=s.bal([e],env,d-1,2,[e2])
                    if b is None: return
                    return rep(1,[('L',e2)],'(%s) map'%b)
            if t[0] in 'PKS':
                e=t[1]; k=r.randrange(18); p=t[2]; at=s.lit('i',env)+' 7 band'
                def change():
                    if t[0]!='S': s.changed.add(p)
                    return s.loose or p not in s.viewed or t[0]=='S'
                if k<=2: return '%s push'%s.lit(e,env) if t[0]!='S' else 'count %d lt (%s push) when'%(p,s.lit(e,env))
                if k==3: return s.lit(('L',e),env)+' append' if t[0]!='S' else rep(1,[('L',e)],r.choice(['list','reverse','() map']))
                if k==4 and t[0]!='P': return rep(0,[opt(e)],'pop')
                if k==5: return rep(0,[at_(e)],at+' peek')
                if k==6 and change(): return rep(0,[at_('u')],s.lit(e,env)+' '+at+' put')
                if k==7: return rep(0,['i'],'count')
                if t[0]=='P':
                    if k==8 and (s.loose or p not in s.changed): s.viewed.add(p); return rep(0,[('L',e)],'view')
                    if k in (9,10): return rep(0,[s.ref(e,p)],s.lit(e,env)+' push count dec ref (fail) else')
                    if k==11: return rep(0,[s.ref(e,p)],"%s ref {'ok () 'no (drop %s push count dec ref (fail) else)} case"%(at,s.lit(e,env)))
                    refs=[x for x,q in env if q==s.ref(e,p)]
                    if refs and r.random()<.3: return rep(0,[s.ref(e,p)],r.choice(refs))
                    if refs and e in ('i',S) and change(): return '%s %s %s'%(r.choice(refs),s.lit(e,env),'put-ref' if e=='i' else r.choice(['put-str','keep-str']))
                    if not refs: x=s.name(); env.append((x,s.ref(e,p))); return "%s push count dec ref (fail) else '%s let"%(s.lit(e,env[:-1]),x)
                    if change(): return '%s %s store'%(s.lit(e,env),r.choice(refs))
            if t[0]=='F':
                e,p=t[1:]; k=r.randrange(6)
                if r.random()<.3: x=s.name(); st.pop(); env.append((x,t)); return "'%s let"%x
                if k<=1: return rep(1,[e],'load')
                if k==2 and e=='i': return rep(1,['i'],'read-ref')
                if k in (3,4) and p and (s.loose or p not in s.viewed): s.changed.add(p); return rep(1,[],s.lit(e,env)+' swap store')
                if s.loose and r.random()<.4: return rep(1,[opt(t)],'ok')
                if k==5 and u==t and p and e not in ('u',('S','u',2)) and (e=='i' or not s.loose): return rep(2,['b'],'eq')
            if t[0]=='T' and c<.9: return s.casev(st,env,d,t)
        if not haspile(t):
            if c>.8 and r.random()<.6: x=s.name(); st.pop(); env.append((x,t)); return "'%s let"%x
            k=r.randrange(4)
            if k==0: return rep(1,[],'print') if r.random()<.7 or t[0]=='F' else rep(1,[],'show print')
            if k==1: return rep(0,[t],'dup')
            if k==2 and u==t and t[0]!='F': return rep(2,['b'],'eq')
            if k==3: return rep(1,[],'drop')
    def casev(s,st,env,d,t):
        r=s.r; pre=''
        if t is None: t=V6; pre=s.lit(V6,env)+' '; under=list(st)
        else: under=st[:-1]
        w=under+([r.choice(s.fin)] if r.random()<.6 else []); cl=list(t[1]); r.shuffle(cl); o=[]; 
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
        r=s.r; o=["('v let 'r let v \"!\" cat r store) 'keep-str let 'read-ref [int ref] [int] effect (load) 'read-ref let 'put-ref [int pile int ref int] [int pile] effect (swap store) 'put-ref let 'put-str [str pile str ref str] [str pile] effect ('v let 'r let v \"!\" cat r store) 'put-str let"]
        for i in range(r.randint(0,3)):
            tin=[r.choice(s.fin) for _ in range(r.randint(0,3))]; tout=[r.choice(s.fin) for _ in range(r.randint(0,2))]; nm='w%d'%i
            b=s.bal(tin,[],3,5,tout)
            if b is None: continue
            # half without an effect, and the others with one before the name or after the body
            how=r.randrange(4); e='[%s] [%s]'%(' '.join(['ty%d'%i]*(len(tin)>0)+[tstr(x) for x in tin[1:]]),' '.join(map(tstr,tout)))
            if how<2: o.append("'ty%d [%s] type"%(i,tstr(tin[0]) if tin else 'int'))
            o.append(["'%s %s effect (%s) '%s let"%(nm,e,b,nm),"%s (%s) effect '%s let"%(e,b,nm),"(%s) '%s let"%(b,nm),"(%s) '%s let"%(b,nm)][how]); s.words.append((nm,tin,tout))
        # a word on a state with piles, that calls itself
        T,l=s.state(1)
        if haspile(T) and r.random()<.7:
            b=s.bal(['i',T],[('m','i')],3,4,['i',T]); b2=s.bal(['i',T],[('m','i')],3,3,['i',T])
            if b and b2:
                o.append(("'st [%s] type 'rec [int st int] [int st] effect ('m let %s m 0 gt (m 1 sub rec) when %s) 'rec let" if r.random()<.5 else "'st [%s] type [int st int] [int st] ('m let %s m 0 gt (m 1 sub rec) when %s) effect 'rec let")%(tstr(T),b,b2))
                o.append("5 %s (%d rec) build print print"%(l,r.randint(0,3)))
        st=[]; env=[]; o.append(s.g(st,env,4,9)); o.append(' '.join('print' for _ in st)); o.append(' '.join(x+' print' for x,_ in env))
        return '\n'.join(o)
# ---- an interpreter that never frees
def toks(x): return [y for w in re.findall(r'"[^"]*"|[()\[\]{}]|[^\s()\[\]{}"]+',re.sub(r'--.*','',x)) for y in (["'"+w[1:],{'=':'let','#':'tag','.':'at'}[w[0]]] if w[0] in '=#.' and w[1:] else [w])]
def parse(t,i,end):
    o=[]
    while i<len(t) and t[i]!=end:
        if t[i] in '([{': x,j=parse(t,i+1,{'(':')','[':']','{':'}'}[t[i]]); o.append((t[i],x)); i=j+1
        else: o.append(t[i]); i+=1
    return o,i
class Wrong(Exception): pass # a list that must not change was changed
class Arr(list): fixed=viewed=0
class V: # a list: n elements of arr from a on. A pile and a stack are all of arr, however long it is.
    def __init__(s,arr,a=0,n=None): s.arr=arr; s.a=a; s.n=n
    def __len__(s): return len(s.arr) if s.n is None else s.n
    def __getitem__(s,k): return s.arr[s.a+k]
    def __iter__(s): return iter(s.arr[s.a:s.a+len(s)])
    def __eq__(s,o): return list(s)==list(o)
class Q(tuple): pass # slots
class Ref:
    def __init__(s,arr,k): s.arr=arr; s.k=k
    def __eq__(s,o): return s.arr is o.arr and s.k==o.k
class Y(int): pass
class St(str): pass
class Env:
    def __init__(s,up): s.v={}; s.up=up
    def get(s,n):
        while s:
            if n in s.v: return s.v[n]
            s=s.up
def fix(v): v.arr.fixed=1; return V(v.arr,v.a,len(v))
def fin(v): return fix(v) if isinstance(v,V) else {k:fin(x) for k,x in v.items()} if isinstance(v,dict) else v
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
                if i<n and code[i]=='effect': i+=1
                if i+1<n and code[i+1]=='let' and isinstance(code[i],str) and code[i][0]=="'": env.v[code[i][1:]]=('W',c[1],env); i+=2; continue
                st.append((c[1],env))
            elif c[0]=='[':
                if i+1<n and isinstance(code[i],tuple) and 'effect' in code[i+1:i+3]: i+=1; continue # what it takes, with what it gives after it
                if i<n and code[i]=='effect': i+=1; st.pop(); continue
                if i+1<n and isinstance(code[i],tuple) and code[i][0]=='(' and code[i+1]=='effect': continue
                if i<n and code[i]=='type': i+=1; st.pop(); continue
                s=[]; run(c[1],s,env,out,fuel); st.append(Q(s))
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
                s=[]; ks=[]; at=0; e=Env(env) # a name right before a word that takes one belongs to the value
                for k,x in enumerate(c[1]):
                    if len(s)==len(ks) and at==k and isinstance(x,str) and x[0]=="'" and not (k+1<len(c[1]) and c[1][k+1] in ('let','at','edit','set','with','tag','ask','of')): ks.append(x[1:]); at=k+1
                    elif k+1==len(c[1]) or (isinstance(c[1][k+1],str) and c[1][k+1][0]=="'" and not (k+2<len(c[1]) and c[1][k+2] in ('let','at','edit','set','with','tag','ask','of'))): run(c[1][at:k+1],s,e,out,fuel); at=k+1
                st.append(dict(zip(ks,s)))
        elif c[0]=='"': st.append(fin(V(Arr(Y(b) for b in c[1:-1].encode()),0,len(c)-2)))
        elif c[0]=="'":
            w=code[i] if i<n else ''
            if w=='let': env.v[c[1:]]=('V',st.pop()); i+=1
            elif w=='at': st.append(st.pop()[c[1:]]); i+=1
            elif w=='tag': st.append(Tag(c[1:],st.pop())); i+=1
            elif w=='edit': b=st.pop(); q=st.pop(); st.append(q[c[1:]]); call(b); v=st.pop(); q=dict(q); q[c[1:]]=v; st.append(q); i+=1
            elif w in ('set','with'): v=st.pop(); st.append(dict(st.pop())); st[-1][c[1:]]=v; i+=1
            elif w=='of': st.append(st[-1][c[1:]]); i+=1
            elif w=='ask': b=st.pop(); q=dict(st.pop()); st.append(q[c[1:]]); call(b); v=st.pop(); q[c[1:]]=st.pop(); st+=[q,v]; i+=1
            else: st.append(St(c))
        elif re.match(r'-?\d+$',c): st.append(int(c))
        elif re.match(r'-?\d+\.\d+$',c): st.append(float(c))
        elif c in ('pile','stack'): st.append(V(Arr()))
        elif c=='slots': st[-1]=Q()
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
        elif c=='push':
            v=st.pop()
            if isinstance(st[-1],Q): st[-1]=Q(st[-1]+(v,))
            elif st[-1].arr.fixed: raise Wrong('push')
            else: st[-1].arr.append(v)
        elif c=='pop':
            p=st[-1]
            if not len(p): st.append(Tag('no',{}))
            elif isinstance(p,Q): st[-1]=Q(p[:-1]); st.append(Tag('ok',p[-1]))
            else: st.append(Tag('ok',p.arr.pop()))
        elif c=='view': st.append(fix(st[-1])); st[-1].arr.fixed=0; st[-1].arr.viewed=1
        elif c=='ref': k=st.pop(); p=st[-1]; st.append(Tag('ok',Ref(p.arr,p.a+k)) if 0<=k<len(p) else Tag('no',{'of':len(p),'place':k}))
        elif c=='load': q=st.pop(); st.append(q.arr[q.k])
        elif c=='store':
            q=st.pop(); q.arr[q.k]=st.pop()
            if q.arr.fixed or q.arr.viewed: raise Wrong('store')
        elif c=='count': st.append(len(st[-1]))
        elif c=='peek': k=st.pop(); p=st[-1]; st.append(Tag('ok',p[k]) if 0<=k<len(p) else Tag('no',{'of':len(p),'place':k}))
        elif c=='put':
            k=st.pop(); v=st.pop(); p=st[-1]
            if 0<=k<len(p):
                if isinstance(p,Q): st[-1]=Q(p[:k]+(v,)+p[k+1:])
                else:
                    p.arr[k]=v
                    if p.arr.fixed or p.arr.viewed: raise Wrong('set')
                st.append(Tag('ok',{}))
            else: st.append(Tag('no',{'of':len(p),'place':k}))
        elif c=='each':
            b=st.pop()
            for x in st.pop(): st.append(x); call(b)
        elif c=='slice': b=st.pop(); a=st.pop(); v=st.pop(); st.append(V(v.arr,v.a+a,b-a))
        elif c=='print': out.append(sh(st.pop(),0))
        elif c=='show': x=sh(st.pop(),0).encode(); st.append(V(Arr(Y(b) for b in x),0,len(x)))
        elif c=='itob': st.append(Y(st.pop()))
        elif c=='btoi': st.append(int(st.pop()))
        elif c=='itof': st.append(float(st.pop()))
        elif c=='float-bits': st.append(struct.unpack('<q',struct.pack('<d',st.pop()))[0])
        elif c=='bits-float': st.append(struct.unpack('<d',struct.pack('<q',st.pop()))[0])
        elif c=='neg': st.append(-st.pop())
        elif c in ('bor','add','sub','mul','band','lt','eq','ge','div','mod','bxor','and','or'):
            b=st.pop(); a=st.pop()
            wrap=lambda x: (x+2**63)%2**64-2**63 if type(x) is int else x # ints wrap at 64 bits
            if isinstance(a,Q): st.append(Q(wrap({'add':lambda x,y:x+y,'sub':lambda x,y:x-y,'mul':lambda x,y:x*y}[c](x,y)) for x,y in zip(a,b)) if c!='eq' else a==b); continue
            st.append(wrap({'add':lambda:a+b,'sub':lambda:a-b,'mul':lambda:a*b,'band':lambda:a&b,'bor':lambda:a|b,'bxor':lambda:a^b,'lt':lambda:a<b,'eq':lambda:a==b,'ge':lambda:a>=b,'and':lambda:a and b,'or':lambda:a or b,'div':lambda:a//b if b>0 else -(a//-b),'mod':lambda:a%abs(b)}[c]()))
        elif c in ('true','false'): st.append(c=='true')
        elif c=='effect': pass
        else:
            b=env.get(c); assert b,c
            if b[0]=='V': st.append(b[1])
            else: run(b[1],st,Env(b[2]),out,fuel)
def sh(v,inn):
    if isinstance(v,float): return next((s if set(s)&set('.en') else s+'.0' for s in ('%.*g'%(p,v) for p in (15,16,17)) if float(s)==v),'nan')
    if isinstance(v,bool): return 'true' if v else 'false'
    if isinstance(v,int): return '%d'%v
    if isinstance(v,dict): return '{'+' '.join("'%s %s"%(k,sh(v[k],1)) for k in sorted(v))+'}'
    if isinstance(v,Tag): return sh(v.v,1)+" '"+v.t
    if isinstance(v,Ref): return 'ref'
    if isinstance(v,V) and len(v) and isinstance(v[0],Y) and all(32<=b<127 for b in v): return bytes(v).decode() if not inn else '"'+bytes(v).decode()+'"'
    return '['+' '.join(sh(x,1) for x in v)+']'
def oracle(code):
    t=toks(PRE)+toks(code); out=[]; run(parse(t,0,None)[0],[],Env(None),out,[200000]); return '\n'.join(out)+('\n' if out else '')
def one(seed,loose=0):
    code=G(seed,loose).program()
    if len(code)>40000: return 'skip'
    try: want=oracle(code)
    except (TimeoutError,RecursionError): return 'skip'
    except Wrong as e: want=e
    res=[]
    if seed%3==0: # a third of them take each name of a field or a tag from the stack
        fields=r"'(\w+) (at|edit|set|with|ask|of|tag)\b"; names=sorted({m[1] for m in re.finditer(fields,code)}); code=' '.join("'%s =N-%s"%(n,n) for n in names)+'\n'+re.sub(fields,lambda m:"N-%s %s"%(m[1],m[2]),code)
    if seed%2: code=re.sub(r"'(\w+) (let|tag|at)\b",lambda m:{'let':'=','tag':'#','at':'.'}[m[2]]+m[1],code) # half of them in the short marks
    for b in BINS:
        p=subprocess.run([b],input=code.encode(),capture_output=True,timeout=60); res.append((p.returncode,p.stdout.decode('latin1'),p.stderr.decode('latin1')))
        if b'a bug in slap' in p.stderr: return ('BUG',seed,p.stderr.decode()[:300],'',code)
        if loose and p.returncode==1 and p.stderr.startswith(b'-- ') and subprocess.run([b,"--check"],input=code.encode(),capture_output=True,timeout=60).returncode: return 'refused'
    if res[0]!=res[1]: return ('BUILDS',seed,str(res[0])[-300:],str(res[1])[-300:],code)
    if isinstance(want,Wrong): return ('A LIST CHANGED',seed,str(want),'',code)
    if res[0][0]: return ('REFUSED',seed,res[0][2][:300],'',code)
    # an empty list of bytes prints as nothing, or "" inside; the oracle can't tell it from []
    a=res[0][1].replace('""','[]'); w=want
    al=[x or '[]' for x in a.split('\n')]; wl=[x or '[]' for x in w.split('\n')]
    if al!=wl: return ('ORACLE',seed,str([(x,y) for x,y in zip(al,wl) if x!=y][:3]),'',code)
    return 'checked'

# random values of one type go into a pack and into a pile, and both must give the same
def packing(seed):
    g = G(seed); r = g.r; kinds = [t for t in FIN if t != 'u'] + [('T', tuple((f"k{i}", t) for i, t in enumerate(r.sample(FIN, r.randint(1, 7))))) for _ in range(20)]; t = r.choice(kinds)
    for _ in range(r.randint(0, 2)): t = r.choice([('L', t), ('S', t, r.randint(1, 3)), ('R', (('m', t), ('n', 'b'), ('a', r.choice(FIN)))), ('T', (('p', t), ('q', 'y'), ('r', r.choice(FIN))))])
    t = 'b' if t == 'y' else t # a list of bytes prints as a text
    puts = " ".join(f"{g.lit(t, [])} put-in" for _ in range(r.randint(0, 9)))
    code = f"'el [{tstr(t)}] type 'fill-pack [el pack] [el pack] effect (false (fill-pack) when {puts.replace('put-in', 'push')}) =fill-pack (=x x print \"kept \" x show cat print) =look\n" \
        f"pack (fill-pack) build =a pile ({puts.replace('put-in', 'push')}) build =b a print b print a (look) each b (look) each a list b expect pack (b append) build a expect a len b len expect"
    for b in BINS:
        p = subprocess.run([b], input=code, capture_output=True, text=True, timeout=60); lines = p.stdout.split("\n"); body = lines[2:-1]
        if p.returncode or p.stderr or lines[0] != lines[1] or body[:len(body)//2] != body[len(body)//2:]: return f"a pack of seed {seed}: {p.stderr[:400]}\n{code}"

# refs kept from turn to turn, as in the loose programs, with some piles turned into packs: each that is accepted does what the piles did
def mixed(seed):
    g = G(seed, 1); r = g.r; head = g.program().split("\n")[0] + "\n"; code = "\n".join(g.kept([]) for _ in range(r.randint(1, 4))).replace("push count dec ref (fail) else", "push-ref").replace("view print", "count print")
    for word in (r"(?<=[\s(])store(?=[\s)])", "put-(ref|str)"): code = re.sub(word, "drop drop", code) if r.random() < .8 else code
    # some of the refs lead into what was finished before the loops began
    code = 'pile (1 push 7 push-ref swap) build drop =over pile ("ab" push-ref swap) build drop =over-str ' + re.sub(r"\bn\d+ ok\b", lambda m: r.choice(["over ok", "over-str ok", m[0], m[0], m[0]]), code)
    part = r.choice([.3, .6, 1]); packs = re.sub(r"(?<=[\s(])pile|^pile", lambda m: "pack" if r.random() < part else m[0], code); got = [subprocess.run([b], input=head + c, capture_output=True, text=True, timeout=60) for b, c in ((BINS[0], code), (BINS[0], packs), (BINS[1], packs))]
    a, b, c = ((p.returncode, p.stdout, p.stderr) for p in got)
    if b != c or "a bug in slap" in b[2] or (not b[0] and a != b): return f"refs into packs of seed {seed}: {a}, {b}, {c}\n{head}{packs}"

# ---- refusals: a program and what its message holds, or None for one that runs
DEEP = "'g [int] [int] effect (" + "pile (" * 20 + ") build drop" * 20 + ") 'g let "
NODE="'node [{'key int 'next {'ok node ref 'no {}} either}] type 'new [node pile int] [node pile node ref] effect ('k let {'key k 'next none} push count dec ref (fail) else) 'new let "
C=[ # (program, text the refusal must hold)
# an error inside of a word of the language, and a type in round brackets that is no body
("pile (1 push view =v (1 add) update v print) build", "both viewed as a list and changed"), ("\"x\" fail map", "apply: which body runs here isn't known"), ("'f [(1)] [] (drop) effect def", "a type is int, float"),
# what an effect says of a ref holds for each call, and a word that nothing calls is checked with the piles and words that it would meet
("'put-at [int pile int ref int] [int pile] (swap store) effect def pile (1 push 0 ref (fail) else =r pile (2 push r 3 put-at) build drop) build print", "in the place of one it was given"),
("(pile (1 push view swap 2 0 put (fail) else drop) build) =unused 1 print", "both viewed as a list and changed"), ("'pair [int pile] [int pile] (view swap 2 0 put (fail) else drop swap drop) effect def (pile (1 push pair) build) =unused 1 print", "both viewed as a list and changed"),
# a field that with gives twice in a word that is never called, and a record that one call of a word must not change for the next
("(1 'x with) =addx ({'x 2 'y 2 'z 3} {'x 2 'y 2} addx eq) =unused 1 print", "only one of them has 'x"),
("(1 'x with) =addx {'x 2} addx {'x 3} eq print", "only one of them has 'x"), ("(1 'x with) =addx (1 'y with) =addy ({'x 2.5} addy addx {'x 2.5} addx addy eq) =unused 1 print", "with: the record has 'x already"),
("'n [{'v int 'up {'ok n ref 'no {}} either}] type 'same [n int] [n] effect (=k k 0 le () (k dec same) if) =same 'kd [n pack n] [n pack n ref] effect (push-ref) =kd [{'v 1 'up none}] list =l l 0 ref (fail) else =r [] [{'v int 'up {'ok n ref 'no {}} either}] ({'v 2 'up r ok}) effect =m m 1 same .v print (pack m kd) =unused", 'one ref points into a pack and the other does not'),
("'tree [{'v int 'kids tree list}] type 'idt [tree] [tree] effect () =idt 'f [{'v int 'kids tree list}] [int] effect (.v) =f {'v 1 'kids [] list} idt f print 3 f print", "f: it takes ['a {'kids tree list 'v int}]"),
("[1 2] list [1 2] list add","only slots will do here"),("pile (pile add) build","only slots will do here"),("['a list-or-slots] [] (dup add drop) effect =f","only slots will do here"),
("[1 2] [1 2 3] add","how many slots is part of the type"),("[1 2] [1.0 2.0] mul","an int is not a float"),("[1 2] 1 add","expected int, got int 2 slots"),("[\"a\"] [\"b\"] add","nor slots of them"),("[[1] [2]] dup add","neither an int nor a float"),
("[1 2] [1 2] lt","it is neither an int nor a float"),("1 2 below","below: expected number slots, got int"),("[true] dup below","neither an int nor a float"),("[1 2] list dup below","only slots will do here"),("[true] list [1] list [2] list pick","only slots will do here"),
("[true] [1 2] [1 2] pick","pick: expected bool 2 slots, got bool 1 slots"),("[1 0] [1 2] [1 2] pick","pick: expected bool 2 slots, got int 2 slots"),("true 1 2 pick","pick: expected"),
("4 slots 1 push 4 slots add print","add: expected slots that hold as many on both sides, got 1 and 0"),("4 slots 4 slots 1.0 push below print","below: expected slots that hold as many on both sides, got 0 and 1"),("2 slots true push [1 2] [3 4] pick print","pick: expected slots that hold as many in all three, got 1, 2 and 2"),
("2 slots 7 push [1 2] list append print","push: 2 more do not fit in 2 slots that hold 1"),("[number] [number] (dup add) effect =f [1 2] f","it is neither an int nor a float"),
("pack (1 push) build 0 get","the elements of a pack differ in size"),("pack (1 push) build 0 1 slice","the elements of a pack differ in size"),("pack (1 push 0 peek) build","the elements of a pack differ in size"),("pack (1 push 2 0 put) build","the elements of a pack differ in size"),
("pack (1 push pop) build","the elements of a pack differ in size"),("pack (1 push empty) build","the elements of a pack differ in size"),("pack (1 push 0 ref) build","the elements of a pack differ in size"),("pack (1 push view) build","the elements of a pack differ in size"),
("pack (1 push pile (0 1 pour) build swap) build","the elements of a pack differ in size"),("true (pack (1 push) build) ([1] list) if","the elements of a pack differ in size"),("pack () build [1] list eq","the elements of a pack differ in size"),
("pack (1 push) build 2 push","a finished pack never changes"),("pack (1 push (print) each) build","Finish it with build first"),("pack =x","one owner"),("pack","ends with a pack it made still open"),("pack (1 push-ref 5 swap store) build","an element of a pack never changes"),("'f [int pack int ref] [int pack] effect (5 swap store) =f","an element of a pack never changes"),("pack (1 push-ref =a a push) build","expected int, got int ref"),
("pile (1 push-ref swap) build drop =a pack (2 push-ref =b true (a) (b) if load drop) build","one ref points into a pack and the other does not"),("pack (1 push-ref swap) build drop =a pile (2 push-ref =b true (a) (b) if load drop) build","one ref points into a pack and the other does not"),("pack (1 push-ref swap) build drop =a pack (2 push-ref =b true (a) (b) if 5 swap store) build","an element of a pack never changes"),("[1] list 0 ref (fail) else swap drop =a pack (2 push-ref =b true (a) (b) if load drop) build","one ref points into a pack and the other does not"),("stack (1 push-ref drop) build","a stack can shrink"),("2 slots 1 push-ref","slots lie inside the value"),("[int pack] [int pack] (0 peek drop) effect =f","peek: expected 'a container, got int pack.\n   the elements of a pack differ in size"),("[int pile] [int pile] (pop drop) effect =f","pop: expected 'a stack-or-slots, got int pile.\n   a pile only grows, so that what points into it stays good. Use a stack"),("'f [int pack] [int pack] effect (f) =f pile (1 push f) build","it must be a pack"),
("'f [int pile] [int pile] effect (f) =f pack (1 push f) build","the elements of a pack differ in size"),("'f [int list] [int] effect (f) =f pack (1 push) build f","the elements of a pack differ in size"),("[int list-or-slots] [int] (sum) effect =s pack (1 push) build s","the elements of a pack differ in size"),
("'f [int pack int pile] [int pile int pack] effect (f) =f","in the order it took them, and here int pile stands for int pack"),("'pack [int] type","'pack is already a type"),
# a test is a bool, and an int is not one
*((t, "an int is not a bool: compare it, as in n 0 neq") for t in ("1 (2) (3) if", "{(1) (2) (3)} if", "3 (dup) (dec) while", "1 assert", "1 2 eq 1 band", "true 1 and", "1 not", "true 1 add", "true 1 eq", "[true 1]", "true (1) (false) if", "'f [int] [bool] effect () 'f let", "{'a true} (inc) 'a edit")),
("1 'true let", "already defined"), ("1 'and let", "already defined"), ("true false lt", "it is neither an int nor a float"),
*((t, "(1) (0) if makes an int of a bool") for t in ("true int-str", "[true false] sum", "datetime .dst 1 add")), ("'f [2.5] [int] effect () 'f let", "a type is int, float, number, byte, bool, sym, str"),
# a name that no program could read again
*((f"5 {t}", "can't be a name") for t in ("=5", "=-1", "=1.5", "'5 let", "=12ab", "='x", "''x let", "' let")), ("5 =of", "already defined by the language"), ("('5 [int] type) drop", "can't be a name"),
# each word of the syntax wants its parts written right before it
("1 ) print", "a stray )"), ('"abc', "the text ends inside a string"), ('"a\\qb"', "unknown escape"), ("a" * 128, "longer than 127"), ("12ab print", "'12ab' is not a number"),
    # a literal is what str-float reads: no hex, and nothing past a float's range
    *((w + " print", f"'{w}' is not a number") for w in ("0x10", "-0x1p3", "1e400", "-1e400", "1e-400", "1.", "1e", "1_000")),
    # each open pile takes one of the stacks: in one word, over a call, and with words that lead back to each other
    ("pile (" * 33 + ") build drop" * 33, "more than 32 piles are open at once"), ("pile (" * 32 + ") build drop" * 32, None),
    (DEEP + "pile (" * 13 + "1 g drop" + ") build drop" * 13, "'g takes 20 stacks and 13 are in use here"), (DEEP + "pile (" * 12 + "1 g drop" + ") build drop" * 12, None),
    ("'ev [int] [int] effect 'od [int] [int] effect ('n let n 0 eq (1) (pile (n 1 sub od push) build 0 get (fail) else) if) 'ev let ('n let n 0 eq (0) (n 1 sub ev) if) 'od let 10 ev print", "'od leads back here while a pile is open"),
    ("'down [int] [int] effect ('n let n 0 eq (0) ([1 2] list (drop n dec down) map sum) if) 'down let ('n let pile (n down push) build sum) 'g let 3 g print", "'down calls itself while a pile is open"),
    ("\n".join(f"'w{i} [int] [int] () effect def" for i in range(100001)) + "\n1 " + " ".join(f"w{i}" for i in range(100001)), "it takes more than 100000 words with an effect, each counted once for each set of types it runs at"),
    # the call that lies too deep is named, not the word's own call of itself before it
    (DEEP + "'f [int] [int] effect ('n let n 0 eq (0) (n 1 sub f " + "pile (" * 13 + "1 g drop" + ") build drop" * 13 + ") if) 'f let 3 f print", "'g takes 20 stacks and 13 are in use here"),
    # the body goes where its effect is, so a branch that does not run defines no word
    ("'f [int] [int] effect 0 ((1 add) 'f let) when 3 f print", "'f has its effect outside of these brackets"), ("'f [int] [int] effect [1 2] ('k let ('n let n 1 add) 'f let k f print) each", "'f has its effect outside of these brackets"), ("'f [int] [int] effect [(1 add) 'f let 1] print", "'f has its effect outside of these brackets"), ("'f [int] [int] effect (1 add) 'f let ((2 add) 'f let) apply", "'f' is already defined"),
    # refs in an effect: each of these is refused, and says why
    # a word may mix the ref that it takes with one into a list, and hand one back: what its caller then stores through may be a finished list
    ("'go [int int ref] [int ref] effect (=r =n n 0 eq (r) ([3] list 0 ref (fail) else swap drop) if) =go pile (7 push 0 ref (fail) else =r 3 r go =q 9 q store) build print", "stands in one place with a ref into a finished list"),
    ("'w [] [int ref] effect ([1] list 0 ref (fail) else swap drop) =w 'st [int pile int ref] [int pile] effect (9 swap store) =st pile (5 push w st) build print", "stands in one place with a ref into a finished list"),
    ("'w [] [int ref] effect ([1] list 0 ref (fail) else swap drop) =w 'outer [bool int ref] [int ref] effect (=r (w) (r) if) =outer 'mid [int pile] [int pile] effect (0 ref (fail) else =r true r outer 9 swap store) =mid pile (5 push mid) build print", "stands in one place with a ref into a finished list"),
    # eq compares refs into any two piles, and must not make one of their types
    ("'n [{'nil int 'at n ref} either] type 'mk [n] [n] effect () =mk (pile (5 #nil mk push 0 ref (fail) else =p [6 #nil mk] list =xs xs 0 ref (fail) else swap drop #at =x p #at mk =y y x eq drop x {'at (=q 7 #nil q store) 'nil (drop)} case xs 0 nth {'nil (print) 'at (drop)} case) build drop) =go go", "a finished list never changes"),
    ("'g [int ref int ref] [bool] effect (eq) 'g let pile (4 push 0 ref (fail) else 'r let pile (4 push 0 ref (fail) else r g print) build print) build print", "Two refs of one type in an effect point into one pile"),

*((t, "needs a 'name before it") for t in ("1 let", "let", "{'a 1} at", "{'a 1} edit", "{'a 1} (inc) edit", "1 tag", "of", "{'a 1} of", "1 2 with")),
# a name from the stack is one that is written there, and not one that a call or a choice brings
*((t, "must be known before the program runs") for t in ("(=k {'a 1} k at) =f 'a f", "true ('a) ('b) if =k {'a 1 'b 2} k at", "'a 0 (dup 3 lt) (inc swap drop 'b swap) while drop =k {'a 1 'b 2} k at", "'a [1 2] (drop drop 'b) each =k {'a 1 'b 2} k at", "['a 'b] (=k {'a 1 'b 2} k at print) each",
    "{'a 'b} .a =k 1 k tag", "[int sym] [int] (at) effect =f")),
("{'a 1} 2 'a with", "with: the record has 'a already"), ("(1 'a with) =f {'a 2} f", "with: the record has 'a already"), ("1 2 'b with", "with: expected"), ("[{'a int 'r}] [{'a int 'b int 'r}] (1 'b with) effect =f {'a 1 'b 3} f", "with: the record has 'b already"), ("(1) (2) (drop) case", "case needs its {'name (body) ...}"),
*((t, "case takes pairs of a 'tag and a (body)") for t in ("1 {} case", "1 {'a} case", "1 {'a 1} case")), *((t, "if takes pairs of a (test) and a (body), then an (else)") for t in ("{(1)} if", "{(1) (2)} if", "{(1) 2 (3)} if")),
("[int] [int] effect", "effect needs [takes] [gives] (body)"), ("[int] type", "type needs 'name [what it stands for]"),
("{1 2}", "a record is {'name value ...}"), ("{'a 1 'a 2}", "'a is in this record twice"), ("{'a}", "'a has no value in this record"), ("{'a 1 2}", "'a has 2 values in this record"),
('["x" fail]', "a literal can't hold code that fails"), ("{'a [\"x\" fail]}", "a literal can't hold code that fails"), ("1 ok {'_ (drop) 'ok (drop)} case", "'_ must be case's last clause"),
*((t, "case by a value takes pairs of a number or a text and a (body), then '_ and a (body) for the rest") for t in ("1 {1 (2) 2 (3)} case", "1 {1 2 '_ (3)} case", "1 {1 (2) '_} case", "1 {1 (2) '_ 3} case", "1 {1 (2) 'a (3)} case")), ("1 {1 (2) \"a\" (3) '_ (4)} case", "case by a value takes numbers alone or texts alone"),
("\"a\" {\"a\" (2) \"b\" (1) \"a\" (3) '_ (4)} case", "case has this value twice"), ("1 {\"a\" (2) '_ (4)} case", "eq: expected int, got str"), ("1.5 {1.5 (1) '_ (3)} case", "case takes tags, ints or texts. Compare floats with if"), ("7 {" + " ".join(f"{i} ({i})" for i in range(201)) + " '_ (0)} case", "case by a value takes 200 values at most, and this one has 201"), ("pile {1 (2) '_ (3)} case", "case: got 'a pile, but a pile, a stack or a pack has one owner"), ("{1 (2) '_ (3)} case", "case needs another value"),
("1 {1 (2) '_ (\"a\")} case", "if: one branch leaves"), ("[1 2] 2 nth", "fail got {'of 2 'place 2}"), ("1 ok {'ok (drop) 'ok (drop)} case", "case has two 'ok clauses"),
("pile (1 push) 5 (drop build) apply print", "build needs its starting value right before it"), ("0 0 add add", "add needs another value, but the stack is empty"),
("'f [zork] [] effect (drop) 'f let", "'zork' is not a type"), ("'f [{int}] [] effect (drop) 'f let", "a record type is {'name type ...}"), ("'f [{'a int 'r}] [] effect (.b) 'f let", "'f says that it takes [{'a int 'r}], but it takes [{'a int 'b 'a 'b}].\n   only one of them has 'b"), ("'t [] type 1 print", "'t stands for no type"),
("(dup apply) dup apply", "the type would contain itself"), ("(1) print", "a body can't be put in a container, compared or printed"), ("pile stack eq", "one is a pile and the other a stack"),
# a word with an effect gets its body, wherever it is
*((t, "'f has an effect but no body") for t in ("'f [int] [int] effect 1 print", "('f [int] [int] effect 1) apply print", "'f [int] [int] effect 'g [int] [int] effect (f) 'g let 1 g print")),
# the limits
("{" + " ".join(f"'f{i} 1" for i in range(257)) + "} print", "more than 256 fields"), ("pile (" * 41 + "1 push" + ") build drop" * 41, "piles are open at once"), ("'f [" + "'a%d " * 65 % (*range(65),) + "] [] effect (" + "drop " * 65 + ") 'f let", "more than 64 type names"),
("'f [" + " ".join("{'a%d int} ref" % i for i in range(70)) + "] [] (" + "drop " * 70 + ") effect def 1 print", "more than 64 piles in one effect, with the kinds of refs"), ("'f [" + "int " * 65 + "] [] effect (" + "drop " * 65 + ") 'f let " + "1 " * 65 + "f", None), ("'f [" + "int pile " * 65 + "] [" + "int pile " * 65 + "] effect () 'f let", "more than 64 piles in one effect"),
("1.0e30 ftoi", "ftoi: 1e+30 does not fit an int"), ("70000 listen {'ok (close) 'no (print)} case", "listen: port 70000 is outside 0-65535"),
("[1 2] 5 get (fail) else print", "fail got {'of 2 'place 5}"), ("[1 2] list -1 get (fail) else print", "fail got {'of 2 'place -1}"),
('"abc" "" split print', "split: expected a separator of at least 1 element"),
("{'x 1 'y 2} (inc) 'z edit print","{'x int 'y int}.\n   only one of them has 'z"),("{'x 1 'y 2} ({'z 3} swap drop) 'x edit 'x at 'y at print","only one of them has 'y"),("{ " + " ".join(f"'{c}{d} {{'left 1 'right 2.5}}" for c in "abcdefgh" for d in range(5)) + " } () 'loop edit","edit: the two types are not the same: only one of them has 'loop\n"),
("pile 'p let","one owner"),("pile dup","one owner"),("pile drop","one owner"),("pile 1 push","still open"),
("pile (drop pile) build","still open"),("(pile) 'mk let mk (1 push) build print",None),
("pile (pile (1 push swap) build drop) build","this body ends with a pile it made still open"),("pile (pile (2 push) build swap 1 push) build print print",None),
("[1 2] list 3 push","finished"),("[1 2] list pop","finished"),("[1 2] list 5 0 put","finished"),
("pile ([1] push (1 push) push) build","expected int 1 slots"),("pile (pile push) build","one owner"),
("pile (1 push \"a\" push) build","expected"),
("0 (dup 3 lt) (pile swap 1 add) while","still open"),("1 (pile) when","still open"),
("{'a pile} 'a at","one owner"),("{'a pile} (1 'a at) build","expected"),
("(1 push) 'p1 let [1] list p1","finished"),
("'f [int] [int] effect (pile (1 push 2 f push) build drop) 'f let 1 f","while a pile is open"),
("'f [int pile int pile] [int pile int pile] effect (swap) 'f let","order"),
("'f [int pile] [] effect (drop) 'f let","takes 1 piles"),
("'f [int] [int] effect (1 add f) 'f let 1 f","too deep"),
("(f) 'f let","not defined"),("'f ['a] ['a] effect (1 add) 'f let","'f says that it takes ['a], but it takes [int]"),
("1 (dup) 'd2 let d2 add print",None),("true ((1 add)) ((2 add)) if 5 swap apply print","known"),
("{'a 0 'b 0 'c 0 'd 0 'e 0 'f 0 'g 0 'h 0 'i 0 'j 0 'k 0 'l 0 'm 0 'n 0 'o 0 'p 0} 'wide let pile (0 (1 1 eq) (swap wide push swap) while drop) build","512 MB"),
("('x let x x) 'k let pile k","one owner"),("{'ok pile} (drop) build","one owner"),
("5 'no tag {'ok (drop 1)} case","expected"),("1 0 div print","div"),("[1 2 3] list 2 5 slice","slice"),
("{'a pile 'b pile} ((swap) 'a edit) build","its body takes"),
("'f [int] [int] effect ('n let 'g [int] [int] effect (n add) 'g let 1 g) 'f let 5 f print","pass it in"),
("[1 2] ('i let 'f [int] [int] effect 5 f print [i i] 'k let (k sum add) 'f let) each","before its body"),
("'f [int] [int] effect [1 2] 'k let (k sum add) 'f let 5 f print","before 'f's effect"),
("0 slots 'g let 'f ['a] [] effect ('x let g [x] cat drop) 'f let","caller"),
("99999999999999999999 print","64 bits"),
# numbers of either kind, and no others
("1 2.5 add", "itof makes a float of an int"), ("2.5 1 lt", "ftoi an int of a float"), ("\"a\" 1 add", "expected int, got str"), ("{'a {'m 1}} (.m) 'a ask", "ask: its body takes"), ("true neg", "it is neither an int nor a float"), ("(add) =f \"a\" \"b\" f", "it is neither an int nor a float"), ("2.5 1.5 mod", "expected int, got float"),
("'t [{'v int 'k t list}] type 'f [t] [t] effect (neg) 'f let", "it is neither an int nor a float"), ("(=a =b a b add) =f {'x 1} dup f", "it is neither an int nor a float"),
("'f [number] [int] effect (1 add) =f", "'f says that it takes [number], but it takes [int]"), ("'f ['a] ['a] effect (dup add) =f", "it is neither an int nor a float"), ("'f [number number] [number] effect (add) =f 1 2.0 f", "an int is not a float"),
# an effect on a body is a claim, which holds for any type that its caller picks
("[int] [str] (inc) effect =f", "'f says that it gives [str], but it gives [int]"), ("['a] ['a] (inc) effect =f", "'f says that it takes ['a], but it takes [int]"), ("['a 'b] ['b 'a] () effect =f", "'f says that it gives ['b 'a], but it gives ['a 'b]"),
("[{'x int}] [int] (.x) effect =f {'x 1 'y 2} f", "only one of them has 'y"), ("[{'x int 'r} {'x int 'q}] [bool] (eq) effect =f", "'f says that it takes"), ("[{'x int 'r}] [int] (.y) effect =f", "only one of them has 'y"),
("[number] [number] (sqrt) effect =f", "'f says that it takes [number], but it takes [float]"), ("[number number] [number] (add) effect =f 1 2.0 f", "an int is not a float"), ("['a list (['a] ['b])] ['a list] (map) effect =f", "'f says that it gives ['a list]"),
("['a] ['a 'a] (dup) effect =f pile f", "one owner"), ("[int] (inc) effect =f", "effect needs [takes] [gives] (body)"), ("[int] [int] (1 'g let g) effect =g", "already defined"), ("[int] [int str] (inc) effect 5 swap apply", "this body says that it gives"),
("[(['a] ['a]) int] [int] (=n =f n 0 eq (0) (n f apply 1 sub go) if) effect =go", "can't take or give a body"), ("[int pile] [int pile] (drop pile) effect =f", "one owner"),
("[int list-or-slots] [int] (=n n 0 eq (0) (n 1 sub f) if) effect =f", "names more than one"),
# a claim about a kind of container holds for each that it names
("['a container] [int] (len) effect =f", "'f says that it takes ['a container], but it takes ['a list-or-slots]"), ("[int list-or-slots] [int list-or-slots {'ok int 'no {}} either] (pop) effect =f", "'f says that it takes [int list-or-slots], but it takes"),
("[int list-or-slots] [int list] (0 1 slice) effect =f", "'f says that it takes [int list-or-slots], but it takes [int list]"), ("[int list] [int list-or-slots] () effect =f", "'f says that it gives [int list-or-slots], but it gives [int list]"),
("[int container] [int list-or-slots] () effect =f", "'f says that it"), ("[int container] [] ((drop) each) effect =f", "'f says that it takes [int container], but it takes [int list-or-slots]"),
*((t, "here two must be of one") for t in ("[int list-or-slots int list-or-slots] [bool] (eq) effect =f", "[int list-or-slots int list-or-slots bool] [int list-or-slots] (=c =b =a c (a) (b) if) effect =f", "[{'a int list-or-slots 'b int list-or-slots}] [bool] (=r r .a r .b eq) effect =f", "[int list-or-slots int list-or-slots ([int list-or-slots] [int])] [int] (=f =b =a a f apply =x b f apply x add) effect =g")),
*((t, "one owner") for t in ("[int pile-or-stack] [int] (len) effect =f", "[int pile-or-stack] [str] (show) effect =f", "[int pile-or-stack int] [int] (=n =p n) effect =f")),
("[int list ([int container] [int])] [int] (apply) effect =f", "but it takes [int list ([int list] [int])]"),
("'tree [{'v int 'kids tree list-or-slots}] type [tree] [int] (.v) effect =f", "a type that names itself can't have list-or-slots"), ("{'a 1} (=x x x) 'a 5 (drop) apply ask", "ask needs its (body) and a 'name right before it"), ("[int list-or-pie] [int] (len) effect =f", "'list-or-pie' is not a type"), ("[{'x int 'x int}] [] (drop) effect =f", "twice"), ("'n [{'k int 'next n list 'r}] type [n] [int] (.k) effect =f", "has no type here"),
# set and ask take a name, and ask its body
("def", "def needs another value"), ("'x def", "def needs another value"), ("5 6 def", "def needs a 'name before it"), ("(1 add) 'x def", "def needs a 'name before it"), ("'p pile def", "'p def: got 'a pile, but a pile, a stack or a pack has one owner"), ("'x 5 def 'x 6 def", "'x' is already defined"), ("5 =def", "already defined by the language"), ("'x (1) def 'x (2) def", "'x' is already defined"), ("'x [int] [str] (inc) effect def", "'x says that it gives [str], but it gives [int]"), ("(y) 'f let 'x (y) def", "'y' is not defined"),
("1 set", "needs a 'name before it"), ("1 'a ask", "ask needs its (body)"), ("{'a 1} 2 'b set", "only one of them has 'b"), ("{'a pile} (1 'a set) build", "one owner"), ("5 =set", "already defined by the language"), ("5 =ask", "already defined by the language"),
# a stop shows what the program got
('"/nope" read (fail) else', "/nope: No such file or directory"), ("5 none (fail) else print", "fail got {}"), ("{'at 3} 'no tag (fail) else print", "fail got {'at 3}"),
("[1 2] list 5 get (fail) else print", "fail got {'of 2 'place 5}"), ("5 none (fail) else print", "fail got {}"), ('"/nope" read (fail) else say', "1: /nope: No such file or directory"), ("(fail) =stop {'a \"x\"} stop", """fail got {'a "x"}"""), ("[] list fail", "fail got []"), ("pile fail", "one owner"), ("(1) fail", "a body can't be put in a container, compared or printed"),
("[] list true (dup fail) () if \"a\" cat say", "-- line 1: \n"), ("1 2 expect", "expect: {'expected 2 'got 1}"), ('["a" "b"] list ["a"] list expect', """expect: {'expected ["a"] 'got ["a" "b"]}"""), ("1 true expect", "an int is not a bool"), ("pile show", "one owner"), ("(1) show", "a body can't be put in a container, compared or printed"),
("300 itob print","not a byte"),("'int [str] type","already a type"),("'f [{'a int 'b {'c int pile 'd str}}] [{'a int 'b {'c int pile 'd str}}] effect () 'f let {'a 1 'b {'c pile 'd 5}} f","in 'b: in 'd: "),("[72] say","it takes"),("'x [int int] type 'f [x] [x] effect","more than one type"),("'x [x list] type 'f [x] [x] effect","must be a record or an either"),("'x [int] type x","is a type"),
("1 {(1) (2)} if","then an (else)"),("pile (65 push) build say","it takes"),("1 'case let","already defined"),("1 0 div print","line 1"),
("("*5000,"deep"),("(pile) (apply) 'g let g","still open"),
("pile pile (swap) build","same pile"),("[] 'e let e count print e print",None),("\"a\" \"b\" cat \"ab\" eq print",None),
("pile ([1 2] list push [3] list push) build ('q let q sum) map print",None),
("{'a 1 'b {'c [1 2] 'd 2.5}} 'b at 'c at 1 peek (fail) else print drop",None),
# slots, stacks and piles each do what the others can't
("pile (1 push pop (fail) else print) build","Use a stack"),("stack (1 push 0 ref (fail) else drop) build","Use a pile"),("stack (1 push view print) build","Use a pile"),
("1 listen (fail) else","ends with a socket still open"),("1 listen (fail) else drop","a socket has one owner"),("1 listen {'_ (1)} case","a socket has one owner"),("1 listen (fail) else 5 recv","a socket sends and receives"),
("stack \"h\" 1 connect (fail) else push","a socket has one owner"),("stack \"h\" 1 connect-tls (fail) else push","a socket has one owner"),("5 close","expected socket, got int"),("(1 add) 'w0 let "+"".join(f"(w{i} w{i}) 'w{i+1} let " for i in range(30))+"0 w30","more than 1000000 words"),
("'g ['a"+" list"*60+"] ['a"+" list"*60+"] effect () 'g let (g) 'w0 let "+"".join(f"(w{i} w{i}) 'w{i+1} let " for i in range(17))+"[1] list "+"".join(f"'x{i} let [x{i}] list " for i in range(59))+"w17","more than 8388608 types"),
("1 'x0 let "+"".join(f"{{'a x{i} 'b x{i}}} 'x{i+1} let " for i in range(40))+"x40 drop","more than 100000000 steps"),
("1 'x0 let "+"".join(f"{{'a x{i} 'b x{i}}} 'x{i+1} let " for i in range(22))+"x22 inc","'b ...}"),("'f [socket] [] effect (drop) 'f let","a socket has one owner"),("event","this is the terminal build"),
("[1 2 3] 0 ref","Use a pile, or a finished list"),("[1 2 3] 0 1 slice","slots are not a list"),("stack 's let","one owner"),("pile (1 push (print) each) build","Loop over its view"),
("4 'n let n slots","written number"),("1 slots 1 push 2 push","all 1 slots are full"),("stack (1 push pile (0 2 pour) build swap) build","pour: 0 to 2 of a pile of 1"),("stack (1 push pile (1 0 pour) build swap) build","pour: 1 to 0 of a pile of 1"),("pile (1 push empty) build","Use a stack"),("true ([1 2]) ([1 2 3]) if print","how many slots is part of the type"),("[[1 2] [3]]","how many slots is part of the type"),
("'f [int stack] [int stack] effect (pop (fail) else drop) 'f let pile (1 push f) build","Use a stack"),("'f [int pile int stack] [int stack int pile] effect (swap) 'f let","here int stack stands for int pile"),

# a list never changes, so what is viewed is never changed
("pile (3 push view 'r let 9 0 put (fail) else drop r print) build","viewed as a list and changed"),("pile (3 push count dec ref (fail) else 'r let view print 9 r store) build","viewed as a list and changed"),
("'f [int pile] [int pile] effect (view print) 'f let 'g [int pile] [int pile] effect (f) 'g let pile (1 push g 9 0 put drop) build","viewed as a list and changed"),
# a ref belongs to one pile, and store changes only a pile that is open and that this word has
("pile (1 push) build 'a let pile (5 a 0 ref (fail) else swap drop store) build","finished list"),("pile (1 push count dec ref (fail) else swap) build drop 9 swap store","finished list"),("[1] list 0 ref (fail) else 9 swap store","finished list"),
("pile (1 push count dec ref (fail) else 'r let pile (2 push count dec ref (fail) else 'q let true (r) (q) if drop) build drop) build","keep refs into two piles apart"),
("'lay [int pile int ref] [int pile] effect (9 swap store) 'lay let pile (1 push count dec ref (fail) else 'r let pile (2 push r lay) build drop) build","keep refs into two piles apart"),
("'lay [int pile int ref] [int pile] effect (9 swap store) 'lay let [1] list 0 ref (fail) else 'r let pile (2 push r lay) build","finished list"),
("'f [int ref] [] effect (9 swap store) 'f let","doesn't take the pile"),("'f [int pile int pile int ref] [int pile int pile] effect (9 swap store) 'f let","takes two piles of int"),
(NODE+"pile (1 new 'a let pile (5 new 'b let b load (drop a ok) 'next edit b store) build drop) build","keep refs into two piles apart"),
(NODE+"pile (1 new drop) build 0 ref (fail) else swap drop 'o let pile (5 new 'b let b load (drop o ok) 'next edit b store) build","stands in one place with a ref into a finished list"),
# a loop is planned from its second turn, whose piles, refs and names are not the first turn's
("pile (1 push view 'v let 9 ref 0 (dup 2 lt) (inc 'i let {'ok (9 swap store) 'no (drop)} case 0 ref i) while drop drop v print) build","viewed as a list and changed"),
("pile (1 push view 'v let 0 ref (fail) else stack swap push 0 (dup 2 lt) (inc 'i let pop (fail) else 'r let 9 r store r push i) while drop () build drop v print) build","viewed as a list and changed"),
("stack 0 (dup 3 lt) (inc 'i let pop {'ok (100 swap store) 'no (drop)} case pile (i push 0 ref (fail) else 'r let swap r push swap) build print i) while drop () build drop","A later turn may meet this"),
("stack 0 (dup 3 lt) (inc 'i let pop 'old let pile (i push count dec ref (fail) else 'r let old {'ok ('q let q r eq drop 100 q store) 'no (drop)} case swap r push swap) build print i) while drop () build drop","A later turn may meet this"),
("'lay [int pile int ref int] [int pile] effect (swap store) 'lay let stack 0 (dup 3 lt) (inc 'i let pop 'old let pile (i push count dec ref (fail) else 'r let old {'ok (100 lay) 'no (drop)} case swap r push swap) build print i) while drop () build drop","stands in one place with a ref into a finished list"),
(NODE+"none [1 2 3] ('i let 'old let pile (i new 'r let old {'ok ('q let q load (drop none) 'next edit q store) 'no (drop)} case r ok swap) build drop) each drop","in 'ok: a finished list never changes"),
# a body can't finish a pile it was given
("{'x 1} .y","only one of them has 'y"), ("1 .x","at: expected {'x"), ("1 '.x let","'.x' is already defined by the language"), ("1 '=x let","'=x' is already defined by the language"), ("1 =x 2 =x","'x' is already defined"), ("=x","let needs another value"), ("#x","tag needs another value"), ("1 '#x let","'#x' is already defined by the language"), ("1 ## print","'##' is not defined"), ("1 1 == print","'==' is not defined"), ("1 = print","'=' is not defined"), ("1 =dup","'dup' is already defined by the language"), (".5 print","'.5' is not defined"),
("pile (1 push () build pile (2 push) build swap) build","made in the same"),("pile 1 push 0 (dup 3 lt) (swap 5 push () build pile (7 push) build print swap inc) while drop () build print","made in the same"),
("([1] list drop f) 'f let f","'f' is not defined"),
# 'colour let lies inside a word of a library, where no program can reach it
("'f [int] [int] effect 'f [int] [int] (=n n 0 gt (n 1 sub f) (0) if) effect def 5 f print", "'f' is already defined. Names are never rebound"),
('"a" jd-int',"'jd-int' is not defined. examples/lib/json.slap defines it: import that file first"),
("1 colour","'colour' is not defined. A word that calls itself"),
("4096 slots 1023 slots 1024 slots 7 push push push 0 peek (fail) else 0 peek (fail) else 0 peek (fail) else print drop drop","words"),
("'t [{'v 'a 'k t list}] type 'f [t] [int] effect ('v at 1 add) 'f let","can't have"),("'f [{'x int 'x float}] [float] effect ('x at) 'f let","twice"),
("[1 2] list 0 ref (fail) else swap drop 5 swap store","a finished list never changes"),
# a type that names itself
("'tree [{'leaf int 'branch tree 2 slots} either] type 'f [tree] [] effect (drop) 'f let","lies inside itself"),("'tree [{'leaf int 'branch tree pile} either] type 'f [tree] [] effect (drop) 'f let","one owner"),
("'tree [{'leaf int 'branch tree list} either] type 'wood [{'leaf int 'branch wood list} either] type 'f [tree] [] effect (drop) 'f let 'g [wood] [] effect (f) 'g let","different names"),
("pile ({'next none} push count dec ref (fail) else 'a let a load (drop a ok) 'next edit a store) build","Name it with type"),
("none [1 2 3] ('i let {'ok (ok) 'no (drop (i print) ok)} case) each {'ok (apply) 'no (drop)} case","two different bodies meet, and which one runs must be known before the program starts"),
("none [] list [0 1] ('i let 'prev let 'old let pile (i push i 0 eq (0 ref (fail) else 'r let (r load inc r store) ok) (old) if 'c let prev print c {'ok (apply) 'no (drop)} case prev print c swap) build) each print drop","two different bodies meet, and which one runs must be known before the program starts"),
("{'f none 'n 0} 3 (dup 0 gt) ('k let (drop (k print) ok) 'f edit (k add) 'n edit k dec) while drop drop","two different bodies meet, and which one runs must be known before the program starts"),
# a word with an effect and a ref from outside it
("pile (1 push count dec ref (fail) else 'r let 'f [int] [int] effect (9 r store) 'f let 5 f drop) build print","Pass in both the ref and its pile"),
("pile (1 push count dec ref (fail) else 'r let 'f [int pile] [int pile] effect (9 r store) 'f let f) build print","Pass in both the ref and its pile"),
("pile (1 push count dec ref (fail) else ok 'o let 'f [int] [int] effect (o {'ok (9 swap store) 'no (drop)} case) 'f let 5 f drop) build print","Pass in both the ref and its pile"),
("pile \"abc\" push count dec ref (fail) else 'r let 'f [int] [int] effect ('n let \"xy\" \"z\" cat r store n) 'f let 5 f drop r load print \"x\" fail","Pass in both the ref and its pile"),
("true (2) (pile \"abc\" push count dec ref (fail) else 'r let 'f [int] [int] effect ('n let \"xy\" \"z\" cat r store n) 'f let 5 f drop r load print \"x\" fail) if print","Pass in both the ref and its pile"),
# messages
(NODE+"pile (1 new 'o let 'f [int] [int] effect (o load (drop 9) 'key edit o store) 'f let 5 f drop) build count print drop","Pass in both the ref and its pile"),
("pile (1 push count dec ref (fail) else 'q let 'q2 let) build","'q2 let: got int pile"),
("'f [int] [int] effect (dup 0 lt (f) () if 250 slots 4096 slots 7 push push 'a let " + "".join(f"a empty 'b{i} let " for i in range(8)) + "".join(f"b{i} len add " for i in range(8)) + ") 'f let 1 f print","'f needs"),
("'tree [{'leaf int 'branch tree list} either] type 'id2 [tree] [tree] effect () 'id2 let 7 print 1 'leaf tag id2 200000 (drop 'x let [x] list 'branch tag id2) for print","nested too deep"),
("'tree [{'leaf int 'branch tree list} either] type 'id2 [tree] [tree] effect () 'id2 let 7 print 1 'leaf tag id2 200000 (drop 'x let [x] list 'branch tag id2) for 'a let a a eq print","7\n-- line 1: this is nested too deep"),
("'f [int] [int] effect ('n let " + "".join(f"n {i} add 'a{i} let " for i in range(2, 12)) + "n 1 add f " + "".join(f"a{i} add " for i in range(2, 12)) + ") 'f let 1 f print","'f needs 613 words"),
("[3] list 'xs let pile (1 push count dec ref (fail) else 'r let false (xs 0 ref (fail) else swap drop) (r) if 5 swap store) build print","stands in one place with a ref into a finished list"),
("[3] list 'xs let pile (1 push count dec ref (fail) else 'r let true (r) (xs 0 ref (fail) else swap drop) if drop 5 r store) build print","stands in one place with a ref into a finished list"),
("'choose [int pile int list bool] [int pile int ref] effect ('c let 'l let 0 ref (fail) else 'r let c (l 0 ref (fail) else swap drop) (r) if) 'choose let pile (1 push [3] list true choose 5 swap store) build print","stands in one place with a ref into a finished list"),
("'choose [int pile int list bool] [int pile int ref] effect ('c let 'l let 0 ref (fail) else 'r let c (r) (l 0 ref (fail) else swap drop) if) 'choose let pile (1 push [3] list false choose 5 swap store) build print","stands in one place with a ref into a finished list"),
("'lay [int pile int ref int] [int pile] effect (swap store) 'lay let [3] list 'xs let pile (1 push count dec ref (fail) else 'r let false (xs 0 ref (fail) else swap drop) (r) if 'm let m 5 lay) build print","stands in one place with a ref into a finished list"),
("'lay [int pile int ref int] [int pile] effect (swap store) 'lay let [3] list 'xs let pile (1 push count dec ref (fail) else drop xs 0 ref (fail) else swap drop 5 lay) build print","stands in one place with a ref into a finished list"),
# a word with an effect that hands out a ref into a list: its caller once stored through it
("[1 2] list =l l 0 ref (fail) else swap drop =a 'f [int] [int ref] effect (drop none {'ok (=q q load drop true (a) (q) if) 'no (drop a)} case) =f 5 1 f store l print","points into a pile that only the word's caller knows"),
]

# programs that once went wrong, and what they print
RUNS = [
# def: a name and then its body, which may say its effect, call itself, be general, or follow an effect that was given before
("'inc-2 (2 add) def 1 inc-2 print 'fact [int] [int] (=n n 2 lt (1) (n n dec fact mul) if) effect def 5 fact print 'pair (=x [x x]) def 1 pair print \"a\" pair print", "3\n120\n[1 1]\n[\"a\" \"a\"]\n"),
("'odd? [int] [bool] effect 'even? [int] [bool] (=n n 0 eq (true) (n dec odd?) if) effect def 'odd? (=n n 0 eq (false) (n dec even?) if) def 7 odd? print 5 ('near (1 add) def near) apply print {'def 3} .def print", "true\n6\n3\n"),
# what is no body right there is a value, as with let: one that is computed, a symbol, and a body that came from elsewhere
("'width 640 def 'height 600 40 add def width height sub print 'kind 'box def kind print 'ann {'name \"Ann\"} def ann .name print (1 add) ('run-it swap def 1 run-it apply) apply print 5 (=v 'w v v mul def w) apply print", "0\n'box\nAnn\n2\n25\n"),
# the code writer leaves values where they are until an op needs them. Each of these once read a place that another value had taken
("{'f 1} dup 2 'g with print print {'f \"x\"} dup [1] 'g with print print", "{'f 1 'g 2}\n{'f 1}\n{'f \"x\" 'g [1]}\n{'f \"x\"}\n"),
("4 slots \"\" push #b {'b (count inc) 'c (5)} case print drop", "2\n"),
("4 #d {'a (drop 1 \"a\" 3) 'd (dup \"b\" swap)} case print print print {'b [5] list 'a [1] list} .b dup 0 get print print", "4\nb\n4\n5 'ok\n[5]\n"),
("{'g {'e 300}} ('e of) 'g edit print drop", "{'g 300}\n"),
("{'f 231} (true) dip (=y (y) 5) 'f edit swap apply print print print {'f 231} (true) dip (dup) 'f edit swap (9 'f set) dip print print drop", "231\n{'f 5}\ntrue\n231\n{'f 9}\n"),
("'f [int {'f int}] [int] effect ((7) dip 'f of =y 9 'f set drop drop drop y) =f 1 {'f 4} f print", "4\n"),
("{'a 1 2 add 'b dup} print {'b [4] list 0 ref (fail) else swap drop load 'a dup} print 5 (=n {'a n 1 add 'b dup}) apply print {'x {'q 1 2 add 'r dup} 'y dup .r} print {'b \"x\" \"y\" cat 'a dup 'c dup} print {'a {'x 1 'y 1 2 add} .y 'b dup} print {'b {'x 1 'y 1 2 add} .y 'a dup} print 5 (=n {'a {'x n 'y n 1 add} .y 'b dup}) apply print", "{'a 3 'b 3}\n{'a 4 'b 4}\n{'a 6 'b 6}\n{'x {'q 3 'r 3} 'y 3}\n{'a \"xy\" 'b \"xy\" 'c \"xy\"}\n{'a 3 'b 3}\n{'a 3 'b 3}\n{'a 6 'b 6}\n"),
("2 slots pile (((count 1 lt (\" \" push) () if) update) dip) build print print", "[]\n[]\n"),
# a word with an effect is compiled once for each set of types, and a short one is written at each call from that one plan: with a constant and without, under open piles of its caller, and with a body, which can only be written out
("'up [int] [int] (=x x 1 add x mul) effect def 3 up print 2 2 add up print 4 up 5 up add print", "12\n20\n50\n"),
("5 =K 'ends [int] [int list] (=n pile (n push pile (K push) build append) build) effect def pile (7 ends append 8 ends append) build print 1 (=i i 9 ends print) apply", "[7 5 8 5]\n[9 5]\n"),
("'same ['a] ['a] () effect def pile (1 push same 2 push) build print 3 (inc) same apply print {'n 1 'p pile} (same (4 push) 'p edit) build print", "[1 2]\n4\n{'n 1 'p [4]}\n"),
("'down [int] [int] (=n n 0 eq (0) (n dec down inc) if) effect def 50 down print 'odd? [int] [bool] effect 'even? [int] [bool] (=n n 0 eq (true) (n dec odd?) if) effect def 'odd? (=n n 0 eq (false) (n dec even?) if) def 10 even? print", "50\ntrue\n"),
("'w0 [int] [int] (inc) effect def " + "".join(f"'w{i+1} [int] [int] (w{i} w{i}) effect def " for i in range(40)) + "1 w3 print false (1 w40 print) when", "9\n"),
# what an effect says of piles and refs: a type that names itself keeps its region, piles may come back in another order, and ['a 'a] takes two piles. And an uncalled word that is fine
("'T [{'v int 'up {'ok T ref 'no {}} either}] type 'mk [T pile T] [T pile] (push) effect def pile ({'v 1 'up none} mk) build len print", "1\n"),
("'T [{'v int 'up {'ok T ref 'no {}} either}] type 'same [T] [T] () effect def pack ({'v 1 'up none} push-ref =r {'v 2 'up r ok} same .up {'ok (load .v) 'no (drop 0)} case print) build len print", "1\n1\n"),
("'T [{'v int 'up {'ok T ref 'no {}} either}] type 'mk [T pile int {'ok T ref 'no {}} either] [T pile T ref] (=up =v {'v v 'up up} push count dec ref (fail) else) effect def pile (1 none mk =a 2 a ok mk load .up (fail) else load .v print) build len print", "1\n2\n"),
("(5 push-ref =r 6 r store) =w 1 print", "1\n"),
("(count dec ref (fail) else =r 6 r store) =w ((5 push-ref =r 6 r store) 'p edit) =w2 1 print", "1\n"),
("'flip [int pile str pile] [str pile int pile] (swap) effect def pile (pile (flip swap) build print) build print", "[]\n[]\n"),
("'keep ['a 'a] ['a 'a] () effect def {'n 1 'p pile} ({'n 2 'p pile} (keep) build print) build print", "{'n 2 'p []}\n{'n 1 'p []}\n"),
("'one ['a 'a] ['a] (drop) effect def pile (1 push 0 ref (fail) else =r pile (2 push 0 ref (fail) else =q r q one load print) build drop) build drop", "1\n"),
("'net platform (close) =w 'c ['a] [] (close) effect def 1 print", "1\n"),
# a word with one call is not written inside of a word that calls itself when its values are large, since each depth would hold them
("'row [int] [int] effect (=k 300 slots k push =v v sum) =row 'down [int] [int] effect (=n n 0 eq (0) (n 1 sub down n row add) if) =down 200000 down print", "20000100000\n"),
(" ".join(f"'w{i} [int] [int] ({i} add) effect def" for i in range(2500)) + " 0 " + " ".join(f"w{i}" for i in range(2500)) + " print", "3123750\n"),
# ['a 'a] is written out at a call only when that type holds a pile or a ref, or is not known yet
("'two ['a 'a] ['a 'a] (swap) effect def pile (1 push-ref =r pile (2 push-ref =q none none two (drop r) else load print (drop q) else load print) build print) build print", "1\n2\n[2]\n[1]\n"),
("'two [{'x int 'r} {'x int 'r}] [{'x int 'r} {'x int 'r}] (swap) effect def pile (1 push-ref =r pile (2 push-ref =q {'x 1 'p r} {'x 2 'p q} two .p load print .p load print) build print) build print", "1\n2\n[2]\n[1]\n"),
("'w0 ['a pile 'a] ['a pile] (push) effect def " + " ".join(f"'w{i} ['a pile 'a] ['a pile] (=v v w{i-1} v w{i-1}) effect def" for i in range(1, 23)) + " pile (false (1 w22) when 1 w3) build len print", "8\n"),
("'s [int] [int] (=a 30 slots a push =b b sum) effect def 'r [int] [int] (=n n 0 eq (0) (n 1 sub r " + "n s add " * 60 + ") if) effect def 100000 r print", "300003000000\n"),
# `of` takes its name from the stack, whatever word left it there
("{'x 5} 'y 'x swap drop of print print {'x 6} 'x 1 drop of print print {'x 7} 1 1 eq ('x) ('x) if of print print", "5\n{'x 5}\n6\n{'x 6}\n7\n{'x 7}\n"),
# a word with an effect may hand out a ref into a list of its own, as its caller never stores through it
("'mk [int] [int ref] effect ('i let [i] list 0 ref (fail) else swap drop) 'mk let 3 mk load print 4 mk 5 mk load swap load print print", "3\n4\n5\n"),
("(1 'x with) =addx (1 'y with) =addy {'z 2.5} addy addx {'z 2.5} addx addy eq print", 'true\n'),
("4 slots 4 slots add print 4 slots 4 slots below print", "[]\n[]\n"),
# a pack: each element takes its own tag's size, in a word that calls itself and in a type that holds packs of itself
("'shape [{'dot {} 'circle float 'rect {'w float 'h float}} either] type pack ({} #dot push 2.0 #circle push {'w 2.0 'h 3.0} #rect push) build =xs xs print xs ({'dot (drop 0.0) 'circle () 'rect (=s s .w s .h mul)} case print) each", "[{} 'dot 2.0 'circle {'h 3.0 'w 2.0} 'rect]\n0.0\n2.0\n6.0\n"),
("'f [int pack int] [int pack] effect (=n n 0 gt (n push n dec f) when) =f pack (3 f) build =xs 'g [int packed] [int] effect (sum) =g xs print xs g print", "[3 2 1]\n6\n"),
("'tree [{'leaf int 'node tree packed} either] type [tree] [int] ({'leaf () 'node (0 swap (total add) each)} case) effect =total pack (1 #leaf push pack (2 #leaf push 3 #leaf push) build #node push) build #node total print", "6\n"),
# refs into a pack: near, far, into another pack, one that was finished since, and the newest that a loop keeps
("'expr [{'num float 'add {'l expr ref 'r expr ref}} either] type 'leaf [expr pack float] [expr pack expr ref] effect (#num push-ref) =leaf 'grow [expr pack expr ref int] [expr pack expr ref] effect (=n =r n 0 le (r) ({'l r 'r r} #add push-ref n dec grow) if) =grow 'eval [expr ref] [float] effect (load {'num () 'add (=n n .l eval n .r eval add)} case) =eval pack (1.5 leaf 10 grow eval print) build =xs xs len print xs xs eq print 0.0 xs ({'num () 'add (=n n .l eval n .r eval add)} case add) each print", "1536.0\n11\ntrue\n3070.5\n"),
("'link [{'at int 'to {'ok link ref 'no {}} either}] type 'chain [link pack link ref int] [link pack link ref] effect (=n =r n 0 le (r) ({'at n 'to r ok} push-ref n dec chain) if) =chain 'total [link ref] [int] effect (load =l l .to {'ok (total) 'no (drop 0)} case l .at add) =total pack ({'at 7 'to none} push-ref 300 chain total print) build =xs pack (xs (push) each xs append) build (.to {'ok (total) 'no (drop 0)} case) map sum 2 div print", "45157\n9002000\n"),
("pack (\"ab\" push-ref =a \"cd\" push-ref =b pack (a push b push a push) build (load print) each) build print pile (3 push-ref =r 4 r store r load print) build print pile (\"ab\" append 99 itob push-ref load print) build print", "ab\ncd\nab\n[\"ab\" \"cd\"]\n4\n[4]\n99\nabc\n"),
("none [1 2 3] (=i =old pack (i push-ref =r old {'ok (load print) 'no (drop)} case r ok swap) build drop) each drop pack (none [1 2 3] (=i =old i push-ref =r old {'ok (load print) 'no (drop)} case r ok) each drop) build print", "1\n2\n1\n2\n[1 2 3]\n"),
("[1 2] list =l l 0 ref (fail) else swap drop =a 'f [int] [int ref] effect (drop none {'ok (=q q load drop true (a) (q) if) 'no (drop a)} case) =f 1 f load print l print 'n [{'v int 'up {'ok n ref 'no {}} either}] type 'same [n int] [n] effect (=k k 0 le () (k dec same) if) =same pile ({'v 1 'up none} 3 same push {'v 2 'up none} 3 same push-ref =r {'v 5 'up r ok} 3 same r store) build (.v) map print", "1\n[1 2]\n[1 5]\n"),
# one pack is finished and the other open
("pack (1 push-ref swap) build drop =a pack (2 push-ref =b true (a) (b) if load print false (b) (a) if load print [a b] (load print) each) build print pile (a push pack (3 push-ref swap) build drop push) build (load print) each", "1\n1\n1\n2\n[2]\n1\n3\n"),
("'n [{'v int 'up {'ok n ref 'no {}} either}] type 'ak [n pack n] [n pack n ref] effect (push-ref) =ak 'sum-up [n ref] [int] effect (load =l l .up {'ok (sum-up) 'no (drop 0)} case l .v add) =sum-up pack ({'v 9 'up none} ak =a {'v 8 'up a ok} ak swap) build =k =top pack (k append {'v 3 'up none} ak =j {'v 4 'up j ok} ak sum-up print {'v 5 'up top ok} ak sum-up print) build len print", "7\n22\n5\n"),
("'get-it [int ref] [int] effect (load) =get-it pack (300 (push) for 7 push-ref get-it print) build len print pile (8 push-ref get-it print) build drop", "7\n301\n8\n"),
# a loop over a pack gives back what each turn made, and a text that lies after a pack is whole
("pack (1 #a push \"b\" #b push) build =xs xs ({'a (int-str) 'b (\"!\" cat)} case print) each 7 int-str =t xs print t print", "1\nb!\n[1 'a \"b\" 'b]\n7\n"),
# the most values that a case takes, on the small C stack of ASan too
("199 {" + " ".join(f"{i} ({i})" for i in range(200)) + " '_ (-1)} case print", "199\n"),
# a body with an effect under ask, and as the last of several ifs
("{'xs pile} ((3 push) 'xs edit [int pile] [int pile int] (count) effect 'xs ask print) build print {'a 1} [int] [int int] (dup 1 add) effect 'a ask print print", "1\n{'xs [3]}\n2\n{'a 1}\n"),
("7 {(false) (drop 1) (true) (inc) [] [] () effect} if print 7 {(false) (inc) (false) (dec) [int] [int] (2 mul) effect} if print", "8\n14\n"),
("-1 -9223372036854775808 mod print 5 -9223372036854775808 mod print -9223372036854775808 -9223372036854775808 mod print -7 -9223372036854775807 mod print", "9223372036854775807\n5\n0\n9223372036854775800\n"),
("[int container] [int container int] (count) effect =n [int list-or-slots] [int] (len) effect =m [1 2] n print print [1] list m print pile (3 push n print) build print", "2\n[1 2]\n1\n1\n[3]\n"),
# a body in the claim takes the same kinds of container as what lies beside it
("[int container ([int container] [int])] [int] (apply) effect =f [1 2] (len) f print [1] list (len) f print [int list-or-slots int list-or-slots] [int] (len swap len add) effect =both [1 2] [3] list both print", "2\n1\n3\n"),
# each container that a word takes is of a kind of its own, and what it gives may be either
("[int list-or-slots int list-or-slots] [int list-or-slots int list-or-slots] (swap) effect =f [1] [2] list f print print [int list-or-slots] [int list-or-slots int list-or-slots] (dup) effect =g [1 2] g print print [int list-or-slots int list-or-slots ([int list-or-slots] [int])] [int] (=body =b =a a body apply) effect =h [1] list [2] (len) h print [int pile-or-stack] [int pile-or-stack] (5 push) effect =k stack (k) build print", "[1]\n[2]\n[1 2]\n[1 2]\n1\n[5]\n"),
# a name from the stack, and a field more
("'a =k {'a 1} k at print {'a 1 'b 2} 'b =j j at print 'a {'a 7} swap at print {'a 1} (inc) k edit print {'a 1} 5 k set print {'a 1} k of print print 3 k tag print pile (1 push) build =xs {'a xs} (dup len) k ask print print", "1\n2\n7\n{'a 2}\n{'a 5}\n1\n{'a 1}\n3 'a\n1\n{'a [1]}\n"),
("5 'y =n n let y print 'x 5 swap let x print true ('a) ('a) if =k {'a 1 'b 2} k at print", "5\n5\n1\n"),
("{'b 1 'c 3.5 'd \"x\"} [1 2] 'a with print {'b 1 'd \"x\"} 3.5 'c with print {} 1 'a with 2 'z with print (0 'n with) =f {'a \"s\"} f print {'z 1.5} f print {'p pile} 3 'q with ((1 push) 'p edit) build print {'q 3} pile 'p with ((1 push) 'p edit) build print", "{'a [1 2] 'b 1 'c 3.5 'd \"x\"}\n{'b 1 'c 3.5 'd \"x\"}\n{'a 1 'z 2}\n{'a \"s\" 'n 0}\n{'n 0 'z 1.5}\n{'p [1] 'q 3}\n{'p [1] 'q 3}\n"),
# effects as claims: they change nothing that a word does, and a word that calls itself knows its own
("[int int] [int] (mul) effect 'area let 3 4 area print [number] [number] (dup mul) effect =square 3 square print 1.5 square print [{'age int 'r}] [{'age int 'r}] ((inc) 'age edit) effect =older {'age 3 'name \"x\"} older print", "12\n9\n2.25\n{'age 4 'name \"x\"}\n"),
("[int] [int] (=n n 1 le (1) (n 1 sub fact n mul) if) effect =fact 5 fact print 'odd? [int] [bool] effect [int] [bool] (=n n 0 eq (true) (n 1 sub odd? ) if) effect =even? (=n n 0 eq (false) (n 1 sub even?) if) =odd? 7 odd? print", "120\ntrue\n"),
("['a list 'b (['b 'a] ['b])] ['b] (=f swap (f apply) each) effect =fold [1 2 3] list 0 (add) fold print [1.5] list \"\" (float-str cat) fold print [{'x int 'r}] [int {'x int 'r}] (=r r .x r) effect =both {'x 1 'y [2 3]} both print print", "6\n1.5\n{'x 1 'y [2 3]}\n1\n"),
("[int pile int ref int] [int pile] (swap store) effect =lay pile (1 push 0 ref (fail) else 5 lay) build print [int pile-or-stack int] [int pile-or-stack] (push) effect =put-in pile (1 put-in) build print stack (2 put-in) build print 4 [int] [int] (inc) effect apply print", "[5]\n[1]\n[2]\n5\n"),
("'pair [{'a 'k 'b 'v}] type [pair] ['k 'v] (=p p .a p .b) effect =apart {'a 1 'b 2.5} apart print print [{'ok 'a 'r} either 'a] ['a] (=other {'ok () '_ (other)} case) effect =or-else 3 ok 4 or-else print \"no\" no 4 or-else print", "2.5\n1\n3\n4\n"),
# a field may take a value from below the record, through edit or set, and of another width
("{'a 1 'b 2} 5 swap (drop) 'a edit print 1 {'a 5 'b 2} (add) 'a edit print {'a 1 'b pile} (5 'a set (1 push count) 'b ask print) build print", "{'a 5 'b 2}\n{'a 6 'b 2}\n1\n{'a 5 'b [1]}\n"),
("{'a 1 'b 2 'c \"x\"} \"abc\" 'b set 7 'c set print {'x 1 'y [1 2 3]} [4 5 6] 'y set {} 'x set print {'a 1 'n {'m 1}} ((inc) 'm edit) 'n edit ('m of) 'n ask print print", "{'a 1 'b \"abc\" 'c 7}\n{'x {} 'y [4 5 6]}\n2\n{'a 1 'n {'m 2}}\n"),
("'pow [number int] [number] effect (=n =x n 0 eq (x x sub) (x n 1 sub pow x add) if) =pow 3 4 pow print 1.5 2 pow print", "12\n3.0\n"),
# a number whose type nothing says is an int, and its loop never runs
("5 pile () build (dup add neg) map print pile () build (=x x x mul x lt drop) each print", "[]\n5\n"),
("(=b =a a b add a b mul sub) =f 2 3 f print 2.0 3.0 f print [1.5 0.5] (add) =g 0.0 swap (g) each print", "-1\n-1.0\n2.0\n"),
# show gives what print shows
("[0 -7] list show \"!\" cat print {'b 1.5 'a \"x\"} show print 'k show print \"as it is\" show print 65 itob show print 3 ok show print none show print pile (1 push 0 ref (fail) else swap) build drop show print", "[0 -7]!\n{'a \"x\" 'b 1.5}\n'k\nas it is\n65\n3 'ok\n{} 'no\nref\n"),
("{'a 1} {'a 1} expect 1.5 1.5 expect \"\" \"\" expect \"same\" print", "same\n"),
# a bool prints as its name, and stands wherever a value does
("true print false print 1 2 lt print 1.5 0.5 lt print [true false] print {'a true 'b 1 2 eq} print true #ok print", "true\nfalse\ntrue\nfalse\n[true false]\n{'a true 'b false}\ntrue 'ok\n"),
("[false true] =b b (=p b (=q [p q] print p q and print p q or print p q eq print p q neq print) each) each true not print",
 "".join("".join(str(x).lower().replace(",", "") + "\n" for x in ([p, q], p and q, p or q, p == q, p != q)) for p in (False, True) for q in (False, True)) + "false\n"),
("'flags [{'up bool 'n int}] type 'flip [flags] [flags] effect ((not) 'up edit) =flip {'up false 'n 2} flip dup print {'n 2 'up true} eq print pile (true push false push 0 peek print view print) build [true false] list eq print 2 slots true push print",
 "{'n 2 'up true}\ntrue\ntrue 'ok\n[true false]\ntrue\n[true]\n"),
("5 (dup 0 gt) (dec) while print [3 0 4] (0 neq) map print 0 [3 0 4] (0 neq (inc) when) each print", "0\n[true false true]\n2\n"),
("pile (1 push count dec ref (fail) else 'r let pile (2 push count dec ref (fail) else 'q let r q eq print q q eq print) build print) build print", "false\ntrue\n[2]\n[1]\n"),
("[3] list 'xs let 'f [int pile int ref int ref] [int pile] effect (load print load print) 'f let pile (1 push count dec ref (fail) else 'r let r xs 0 ref (fail) else swap drop f xs 0 ref (fail) else swap drop r f) build print", "3\n1\n1\n3\n[1]\n"),
("[3] list 'xs let 'f [{'p int pile 'n int} int ref] [{'p int pile 'n int}] effect (load print) 'f let {'p pile 'n 0} ((1 push) 'p edit xs 0 ref (fail) else swap drop f) build print", "3\n{'n 0 'p [1]}\n"),
("[3] list 'xs let pile 7 push (0 ref (fail) else 'r let true (r) (xs 0 ref (fail) else swap drop) if load print) build print", "7\n[7]\n"),
("[3] list 'xs let ('c let 0 ref (fail) else 'r let c (r) (xs 0 ref (fail) else swap drop) if load print) 'look let pile (7 push true look false look) build print", "7\n3\n[7]\n"),
("pile (1 push count dec ref (fail) else 'r let [3] list 0 ref (fail) else swap drop r eq print r r eq print 5 r store) build print", "false\ntrue\n[5]\n"),
("'choose [int pile int list bool] [int pile int ref] effect ('c let 'l let 0 ref (fail) else 'r let c (l 0 ref (fail) else swap drop) (r) if) 'choose let pile (1 push [3] list 'l let l true choose load print l false choose load print) build print", "3\n1\n[1]\n"),
("[3] list 'xs let pile (1 push count dec ref (fail) else 'r let true (r) (xs 0 ref (fail) else swap drop) if load print false (r) (xs 0 ref (fail) else swap drop) if load print) build print", "1\n3\n[1]\n"),
("none [1 2] ('i let 'old let pile (i push count dec ref (fail) else 'r let 5 r store r swap) build print ok) each {'ok (load print) 'no (drop)} case", "[5]\n[5]\n5\n"),
("none [1 2] ('i let drop pile (i push count dec ref (fail) else 'r let 5 r store r swap) build print ok) each {'ok (load print) 'no (drop)} case", "[5]\n[5]\n5\n"),
("none [1 2] (drop {'ok (ok) 'no (drop (8 print) ok)} case) each {'ok (apply) 'no (drop)} case", "8\n"),
("(9 print) ok 3 (dup 0 gt) (dec) while drop {'ok (apply) 'no (drop)} case", "9\n"),
("[1 2] ('i let (i print) ok [5 6] ('k let k print) each {'ok (apply) 'no (drop)} case) each", "5\n6\n1\n5\n6\n2\n"),
("'f [{'a int 'b int} pile {'b int 'a int} ref] [{'a int 'b int} pile] effect ({'a 1 'b 2} swap store) 'f let pile ({'a 5 'b 6} push count dec ref (fail) else f) build print", "[{'a 1 'b 2}]\n"),
("pile (1 push count dec ref (fail) else 'r let 'f [int] [int] effect (r load add) 'f let 5 f print) build print", "6\n[1]\n"),
("{'name \"Ann\" 'in {'x 5}} 'ann let ann .name print ann .in .x print ann (.x) 'in edit print", "Ann\n5\n{'in 5 'name \"Ann\"}\n"),
("3 =x (x add) =add-x 4 add-x print (=y =z y z sub) =less 1 5 less print {'a 5 =b b} =r r print 5 #ok print {} #no {'ok (drop 1) 'no (drop 2)} case print","7\n4\n{'a 5}\n5 'ok\n2\n"),
("5 'pile tag {'pile (print)} case 5 'list tag print", "5\n5 'list\n"),
("5 (drop [1 2] false) (drop 3) while [7 8 9] drop print", "[1 2]\n"),
("5 (drop [1 2] false) (drop 3) while print", "[1 2]\n"),
("[none none] list 'g let 'second ['a list] ['a] effect (1 peek (fail) else swap drop) 'second let 'f [int] [int] effect (g ({'ok (add) 'no (drop)} case) each) 'f let g second print 1 f print", "{} 'no\n1\n"),
("5 'a tag 'g let 'wrap ['a] ['a list] effect ('x let [x x] list) 'wrap let 'f [int] [int] effect (g {'a (add) 'b ('r let r 'x at r 'y at add add)} case) 'f let g wrap ({'a (print) 'b (drop 777 print)} case) each 1 f print", "5\n5\n6\n"),
("[] 'e let 'f [int] [int] effect (e len add) 'f let 1 f print e print", "1\n[]\n"),
("{'a 0 'b 0 'c 0 'd 0 'e 0 'f 0 'g 0 'h 0 'i 0 'j 0 'k 0 'l 0 'm 0 'n 0 'o 0 'p 0} 'wide let 0 1000 range (drop wide) map 'xs let (pile) 'mk let 0 (dup 5000 lt) (mk (xs append) build drop 1 add) while print", "5000\n"),
("[1 true (2) (\"b\" fail) if] print", "[1 2]\n"),
("'p ['a] [] effect (print) 'p let \"ab\" p [65 66] p", "ab\n[65 66]\n"),
("([1 2 3 4 5 6 7 8] drop) 'a let a (pile 5 push 6 push) 'mk let mk (7 push) build print", "[5 6 7]\n"),
("pile (4 push 5 push count push) build print", "[4 5 2]\n"),
("'pt [{'x int 'y int}] type 'far [pt list] [int] effect (0 swap ('x at max) each) 'far let [{'x 3 'y 1} {'x 7 'y 2}] list far print", "7\n"),
("pile ([104 105 10] ('i let i itob push) each 33 itob 1 put print) build dup out count print 0 peek (fail) else btoi print print", "{} 'ok\nh!\n3\n104\n[104 33 10]\n"),
("[1 5 9] ('n let {(n 3 lt) (\"small\") (n 6 lt) (\"mid\") (\"big\")} if say) each", "small\nmid\nbig\n"),
("{} 'a tag 'z let [z 1 'b tag 2 'c tag 3 'd tag {} 'e tag 6 'f tag] ({'a (drop 10) 'c (20 add) 'd (30 add) 'e (drop 40) '_ (0)} case print) each", "10\n0\n22\n33\n40\n0\n"),
("7 {'n 1 'xs pile 'm 2} ((count swap) 'xs edit swap 'k let (k push 9 push) 'xs edit (5 add) 'n edit ('v let v v) 'm edit (add) dip) build print print", "{'m 2 'n 6 'xs [0 9]}\n9\n"),
]
RUNS += [
("[{'x 1 'y 2} {'x 3 'y 4}] 'l let l ('y at) map print l ('y at 4 eq) filter print {'x 1 'y 2} ok ('y at ok) then (fail) else print", "[2 4]\n[{'x 3 'y 4}]\n2\n"),
("{'a 1 'b 2 'c 3 'd 4} " + "".join(f"'q{i} let {{'a q{i} 'b q{i} 'c q{i} 'd q{i}}} " for i in range(4)) + "'w let {'n 1 'w w} (5) 'n edit 'n at print print", "5\n1\n"),
("0 (dup 3 lt) (" + "pile (1 push " * 32 + ") build drop " * 32 + "1 add) while print", "3\n"),
]
RUNS += [
("4 slots 7 push 8 push print [7 8 9] 5 1 put print print [7 8 9] pop print print 0 [1 2 3] (add) each print [[1 2] [3 4]] print [1 2] [1 2] eq print", "[7 8]\n{} 'ok\n[7 5 9]\n9 'ok\n[7 8]\n6\n[[1 2] [3 4]]\ntrue\n"),
("[1 2] 'a let a pop drop 5 push print a print a list print [[1 2] list [3] list] list print [] list print", "[1 5]\n[1 2]\n[1 2]\n[[1 2] [3]]\n[]\n"),
("stack (1 push 2 push pop (fail) else print) build print stack ([1 2 3] append (count 1 gt) (pop (fail) else print) while 9 0 put drop) build print", "2\n[1]\n3\n2\n[9]\n"),
("pile (3 push view 'r let 4 push r print) build print pile (7 push 0 ref (fail) else 'r let 8 push 9 r store) build print", "[3]\n[3 4]\n[9 8]\n"),
("pile (1 push count dec ref (fail) else 'a let 0 ref (fail) else a eq print 2 push count dec ref (fail) else a eq print a print) build print \"abc\" 1 ref (fail) else load btoi print 3 ref print print", "true\nfalse\nref\n[1 2]\n98\n{'of 3 'place 3} 'no\nabc\n"),
("-7 2 div print -7 2 mod print 7 -2 div print 7 -2 mod print -7 -2 div print -7 -2 mod print", "-4\n1\n-3\n1\n4\n1\n"),
("'tree [{'leaf int 'branch tree list} either] type 'total [tree] [int] effect ({'leaf () 'branch (0 swap (total add) each)} case) 'total let 'grow [int] [tree] effect ('n let n 0 eq (1 'leaf tag) ([n 1 sub grow n 1 sub grow] list 'branch tag) if) 'grow let 1 grow dup print total print 10 grow total print", "[1 'leaf 1 'leaf] 'branch\n2\n1024\n"),
# a list stored through a ref outlives the turn, the word and the call that made it
("pile ([1] list push count dec ref (fail) else 'r let 0 (dup 300 lt) ('i let pile (i push i push) build r store i 1 add) while drop [1 2 3] (drop pile (5 push 6 push 7 push) build drop) each) build print", "[[299 299]]\n"),
("'lay [int list pile int list ref int] [int list pile] effect ('i let 'r let pile (i push i push) build r store) 'lay let pile ([1] list push count dec ref (fail) else 'r let 0 (dup 300 lt) ('i let r i lay i 1 add) while drop pile (1 push 2 push 3 push) build drop) build print", "[[299 299]]\n"),
("('r let \"ab\" \"cd\" cat r store) 'lay let pile (\"q\" push 0 ref (fail) else lay \"wx\" \"yz\" cat print) build print pile (\"q\" push 0 ref (fail) else 'r let 1 (drop \"ab\" \"cd\" cat r store) for \"wx\" \"yz\" cat print) build print", 'wxyz\n["abcd"]\nwxyz\n["abcd"]\n'),
# a ref kept from turn to turn: it loads what finished lists hold, and stores while its pile stays open
("stack 0 (dup 3 lt) (inc 'i let pop {'ok (load print) 'no (drop)} case pile (i push 0 ref (fail) else 'r let swap r push swap) build print i) while drop () build drop", "[1]\n1\n[2]\n2\n[3]\n"),
("none pile (0 (dup 3 lt) ('i let i push count dec ref (fail) else 'r let swap {'ok (100 swap store) 'no (drop)} case r ok swap i inc) while drop) build print drop", "[100 100 2]\n"),
(f'"{TMP}/w" "hi" write print "{TMP}/w" "ho" write print "{TMP}/w" read print "{TMP}/none/w" "a" write {{\'ok (drop) \'no (len 0 gt print)}} case', "{} 'ok\n{} 'ok\n\"ho\" 'ok\ntrue\n"),
# C's division, and the smallest int, whose opposite is no int
("[-7 7 -8 8 0] list 'l let l (2 quot) map print l (-2 quot) map print [-7 7] list (-3 quot) map print -9223372036854775808 10 quot print -9223372036854775808 1 quot print", "[-3 3 -4 4 0]\n[3 -3 4 -4 0]\n[2 -2]\n-922337203685477580\n-9223372036854775808\n"),
# a day past the end of its month is one of the next, and 0 is the last of the month before
("[[2026 9 23] [1999 11 26] [2024 12 0] [2020 1 29] [2021 1 29] [1900 0 1] [9999 11 31]] ('t let t 0 get (fail) else t 1 get (fail) else t 2 get (fail) else calendar 'd let [d 'year at d 'month at d 'day at d 'weekday at d 'yearday at d 'hour at] print) each",
 "[2026 9 23 5 295 0]\n[1999 11 26 0 359 0]\n[2024 11 31 2 365 0]\n[2020 1 29 6 59 0]\n[2021 2 1 1 59 0]\n[1900 0 1 1 0 0]\n[9999 11 31 5 364 0]\n"),
("datetime 'd let d 'year at 2025 gt d 'month at 12 lt d 'yearday at 366 lt and and print", "true\n"),
("[0 7 -7 10 -120 9223372036854775807 -9223372036854775808] ('n let n int-str print) each", "0\n7\n-7\n10\n-120\n9223372036854775807\n-9223372036854775808\n"),
('"/none/x" read print "/tmp" read print "/none/x" "a" write print', '"/none/x: No such file or directory" \'no\n"/tmp: Is a directory" \'no\n"/none/x: No such file or directory" \'no\n'),
(f'"{TMP}/dir" ls print "{TMP}/dir/a b" ls print "/none" ls print "{TMP}/w" ls {{\'ok (drop) \'no (len 0 gt print)}} case', '["a b"] \'ok\n[] \'ok\n"/none: No such file or directory" \'no\ntrue\n'),
# sockets: a client and its server in one program
(f"""{PORT} listen (fail) else "127.0.0.1" {PORT} connect (fail) else swap accept (fail) else (swap) dip swap "hi" send print close 9 recv print 9 recv print close
    {PORT} listen {{'ok (close "" print) 'no (print)}} case close""", "{} 'ok\n\"hi\" 'ok\n\"\" 'ok\nlisten: port "+f"{PORT}: Address already in use\n"),
# print shows a text as text only when a terminal would show each of its bytes, so a stranger's text can't forge a line
('"a\\nb" print ["a\\tb" "ok"] list print pile (27 itob push) build print "say it" print "a\\nb" say', "[97 10 98]\n[[97 9 98] \"ok\"]\n[27]\nsay it\na\nb\n"),
# a path longer than any the system takes is a missing file like any other, named in the reason
("pile (5000 (drop 97 itob push) for) build 'path let path read {'ok (drop false) 'no (path \": File name too long\" cat eq)} case print path ls {'ok (drop false) 'no (path starts-with)} case print", "true\ntrue\n"),
# the words that find, cut and sort, on any list
("[1 2 3] list 'a let a 5 take print a 2 take print a 5 skip print a 1 skip print a 2 get (fail) else print [7 8] 1 get (fail) else print", "[1 2 3]\n[1 2]\n[]\n[2 3]\n3\n8\n"),
('"a,b,,c," "," split print "" "," split print "a--b---c" "--" split print [1 0 2] list [0] list split print', '["a" "b" "" "c" ""]\n[""]\n["a" "b" "-c"]\n[[1] [2]]\n'),
('"hello" "he" starts-with print "he" "hello" starts-with print "hello" "lo" ends-with print "lo" "hello" ends-with print "ho" "" ends-with print', "true\nfalse\ntrue\nfalse\ntrue\n"),
('"aab" "ab" find print "aab" "" find print "" "a" find print [1 2 3] list [3] list find print [1 2 3] list [2 1] list has print', "1 'ok\n0 'ok\n{} 'no\n2 'ok\nfalse\n"),
("[3 1 2 3 0 -5] list (lt) sort print [] list (lt) sort (1 add) map print [7] list (gt) sort print", "[-5 0 1 2 3 3]\n[]\n[7]\n"),
# equal elements keep their order, for each length up to 40
("0 40 range ('n let pile (n ('i let i 7 mul 5 mod 'key let {'key key 'place i} push) each) build ('y let 'x let x 'key at y 'key at lt) sort".replace("(n (", "(0 n range (")
 + " 'r let 1 (dup n lt) ('i let r i dec get (fail) else 'x let r i get (fail) else 'y let x 'key at y 'key at lt x 'key at y 'key at eq x 'place at y 'place at lt and or assert i inc) while drop r len n expect) each 1 print", "1\n"),
# a word that runs a body inside a pile it opens
("('f let pile (1 push f apply) build) 'w let (2 push) w print (5 0 put (fail) else drop) w print", "[1 2]\n[5]\n"),
("'m [{'p int pile 'n int}] type 'g [m] [m] effect ((7 0 put (fail) else drop) 'p edit) 'g let ('f let {'p pile 'n 0} ((1 push) 'p edit g f apply) build print) 'w let (g (inc) 'n edit) w () w", "{'n 1 'p [7]}\n{'n 0 'p [7]}\n"),
("('f let pile (1 push 0 ref (fail) else f apply) build) 'w let (9 swap store) w print (load push) w print", "[9]\n[1 1]\n"),
# and one stored into a pile the turn made itself goes with that pile
("0 10000 range 'xs let 0 (dup 700 lt) (pile ([1] list push count dec ref (fail) else 'r let pile ([1 2 3 4 5 6 7 8 9 10] (drop xs append) each) build r store) build drop 1 add) while print", "700\n"),
# what a ref, or a list inside slots, leads to outlives the turn that made it
("[1] list 0 ref (fail) else swap drop [2 3 4] ('i let drop pile (i push) build 0 ref (fail) else swap drop pile (9 push 9 push) build drop) each load print", "4\n"),
("[[1] list] [5 6] ('i let drop [pile (i push) build] pile (9 push 9 push) build drop) each print", "[[6]]\n"),
("none 'r let pile (1 push) build drop r {'ok (load) 'no (drop 5)} case print", "5\n"),
# the shortest text that reads back as the float, and nothing but a decimal number read as one
("[0.1 2.0 0.30000000000000004 1e300 -0.0 5e-324] (float-str print) each 0.0 0.0 div float-str print 1.0 0.0 div float-str print", "0.1\n2.0\n0.30000000000000004\n1e+300\n-0.0\n5e-324\nnan\ninf\n"),
("-0.0 abs print 0.0 abs print -2.5 abs print 2.5 abs print", "0.0\n0.0\n2.5\n2.5\n"),
('["1" "-1.5E+3" "00.50" "0e999" "1e-310" "1e999" "0.1e-400" "" "-" "1." ".5" " 1" "1 " "0x1" "inf" "nan" "1e" "1e+" "+1"] (str-float {\'ok (float-str) \'no (drop "no")} case out " " out) each', "1.0 -1500.0 0.5 0.0 1e-310" + " no" * 14 + " "),
# the first byte that is no UTF-8: a cut, overlong, surrogate or too high one
("[[] list [65 0 66] list [195 188 230 176 180 240 144 133 145] list [65 192 128] list [237 160 128] list [244 144 128 128] list [65 66 230 176] list [128] list] ('l let pile (l (itob push) each) build str-utf8 print) each", "\"\" 'ok\n[65 0 66] 'ok\n[195 188 230 176 180 240 144 133 145] 'ok\n1 'no\n0 'no\n0 'no\n2 'no\n0 'no\n"),
# C's floor, round, exp, log and atan2, down to the sign of a 0 and the float just below a half
("[2.5 -2.5 -0.3 0.0 -0.0 0.49999999999999994 -4503599627370495.5 4503599627370497.0] ('x let x floor x eq print x floor float-bits x round float-bits sub print x round print) each",
 "false\n-2251799813685248\n3.0\nfalse\n0\n-3.0\nfalse\n4607182418800017408\n-0.0\ntrue\n0\n0.0\ntrue\n0\n-0.0\nfalse\n0\n0.0\nfalse\n0\n-4503599627370496.0\ntrue\n0\n4503599627370497.0\n"),
("1.0 exp print 0.0 log print -1.0 log dup eq print 2.0 log print 1.0 -1.0 atan2 print -0.0 -1.0 atan2 print", "2.718281828459045\n-inf\nfalse\n0.6931471805599453\n2.356194490192345\n-3.141592653589793\n"),
(harness.source("strings") + "[\"12\" \"-7\" \"007\" \"-\" \"\" \"1x\" \"+1\" \"999999999999999999\" \"1000000000000000000\" \"--1\"] (to-int {'ok (print) 'no (drop \"no\" print)} case) each", "12\n-7\n7\nno\nno\nno\nno\n999999999999999999\nno\nno\n"),
# a float and the bits it is made of
("1.0 float-bits print 4607182418800017409 bits-float print -0.0 float-bits print 0.1 float-bits bits-float 0.1 eq print", "4607182418800017408\n1.0000000000000002\n-9223372036854775808\ntrue\n"),
# a branch on a name, where the code so far fills its block to the end
("[1 0 1] ('x let x x add print " + "'x print " * 675 + "x 0 neq (1) (2) if print) each", "".join(f"{2 * x}\n" + "'x\n" * 675 + f"{2 - x}\n" for x in (1, 0, 1))),
]
# Lua cases, with what they print or the error they end in. tests/run_lua.py has more
LUA = [
("fraction-past-16-bits", "print(tostr(0x0.12345, 1), tostr(0b0.11111111111111111, 1))", "0x0000.1234\t0x0000.ffff\n", 0),
("clear-and-add", "t={} t.a=1 t.b=2 t.c=3 t.d=4 for k,v in pairs(t) do print(k,v) if v<10 then t[k]=nil t[k..'x']=v+10 end end", "a\t1\nb\t2\nc\t3\nd\t4\nax\t11\nbx\t12\ncx\t13\ndx\t14\n", 0),
("divide", "print(-1/3, 1/-3, 7/-2, -7\\2, -7%3, 1/0, -1/0)", "-0.3333\t-0.3333\t-3.5\t-4\t2\t32768\t-32768\n", 0),
("texts", "print(tostr(1.5,1), tostr(-1,3), tostr(nil), tostr(true), tostr(), chr(72,105), sub('hello',2,-2), sub('ab',3), #('a'..'b'..12), type(nil), tostr(-3)) local t={} t['a'..1]=5 print(t.a1, t['a'..'1'], 'x'..-0.5, 'a'..1=='a1')", "0x0001.8000\t0xffff0000\t[nil]\ttrue\t\tHi\tell\t\t4\tnil\t-3\n5\t5\tx-0.5\ttrue\n", 0),
("endless", "while true do end", "lua: line 1: ran more than 20000000 instructions", 1),
("assign-in-parentheses", "x=1 (x)=2 print(x)", "expected a name or a field to assign to, found '('", 1),
]
def runs(c):
    for b in BINS:
        r = subprocess.run([b], input=c[0], capture_output=True, text=True, timeout=60)
        if (r.returncode, r.stdout, r.stderr) != (0, c[1], ""): return f"{c[0]}\n  wanted {c[1]!r}, got {(r.stdout + r.stderr)[:400]!r}"
# an error without the line of the program that it quotes and the marks below, which would hold any text that the program holds
def said(text): return re.sub(r"\n\n    .*\n    [ \t]*\^+(?=\n)", "", text)
# (program, the line and the word that its error marks)
MARKS = [("1 2 add drop\n  \"\u00e9\" drop\t'a 1 add drop", 2, "add"), ("[1 2]\nlist 5\nget (fail) else drop", 3, "fail"), ("(1 0 div) 'f let\n\nf\n'x let", 1, "div"), ("'f [int] [int] effect (0\nmod) 'f let\n1 f drop", 2, "mod"),
    ("1 (2 [3\n4", 1, "["), ('1 drop "ab\nc', 1, '"'), ("1\n)", 2, ")"), ("1 (2) (3 4)\nif drop", 2, "if"), ("[1 2] list 1 9\nslice drop", 2, "slice"), ('(drop\n"no" fail)\n\'g let 1\ng', 2, "fail"), ("1 0\u0000", 1, "\u0000"), ("\ufeff1", 1, "\ufeff1"),
    ('"' + "\u00e9" * 150 + '" drop "' + "\u00e9" * 150 + '" 1 add', 1, "add")]
def marked(c):
    text, line, word = c
    for b in BINS:
        r = subprocess.run([b, "--headless"], input=text.encode(), capture_output=True, timeout=20); got = r.stderr.decode()
        where = re.fullmatch(r"-- line (\d+): [\s\S]*?\n\n    (.*)\n    ([ \t]*)(\^+)\n", got)
        if r.returncode != 1 or not where or int(where[1]) != line or where[2][len(where[3]):][:len(where[4])] != word: return f"{text!r}: wanted a mark under {word!r} on line {line}, got\n{got}"
def refusal(c):
    r = subprocess.run([BINS[1]], input=c[0], capture_output=True, text=True, timeout=60)
    e = r.stdout + said(r.stderr)
    ok = r.returncode == 0 and not r.stderr if c[1] is None else r.returncode == 1 and c[1] in e and "runtime error" not in e and "a bug" not in e
    return None if ok else f"{c[0]}\n  wanted {c[1]!r}, got {e[:400]}"
DOC = '{"a":[1,2.5,-3e2,{"b":"x\\n\\u20ac\\ud83d\\ude00"}],"c":null,"d":[]}'
LUA_RUN = harness.source("lua-run")
def lua(c):
    path, args, want, code, b = c
    r = subprocess.run([b, path, *args], input=LUA_RUN.encode(), capture_output=True, timeout=60)
    out = r.stdout if code == 0 else said(r.stderr.decode()).encode()
    if r.returncode != code or (out != want if code == 0 else want not in out): return f"lua {os.path.basename(path)}: wanted {want[-300:]!r}, got exit {r.returncode} {out[-300:]!r} {r.stderr[-300:]!r}"
# run_lua.py tests the plain build. The ASan build runs its Lua files as one and its pico8 cases as one, since most of a run goes to checking lua.slap, and each cart
def lua_cases():
    def write(name, text):
        with open(f"{TMP}/{name}.lua", "w") as f: f.write(text)
        return f"{TMP}/{name}.lua"
    def joined(name, texts): return write(name, "\n".join(f"print('#{i}')\ndo\n{t}\nend" for i, t in enumerate(texts)))
    pico8 = ast.literal_eval(next(n.value for n in ast.parse(open("tests/run_lua.py").read()).body if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "PICO8"))
    files = joined("all", [open(f).read() for f in sorted(glob.glob("tests/lua/*.lua"))])
    cases = [(files, [], subprocess.run(["lua", files], capture_output=True, check=True).stdout, 0, BINS[1]), (joined("pico8", [t for _, t, _ in pico8]), [], "".join(f"#{i}\n{w}" for i, (_, _, w) in enumerate(pico8)).encode(), 0, BINS[1])]
    for f in sorted(glob.glob("tests/pico8/*.p8") + glob.glob("tests/tic80/*.lua")):
        if f == "tests/tic80/pads.lua": continue      # it needs a window
        cases.append((f, [re.search(r"^-- frames: (\d+)$", open(f).read(), re.M).group(1)], open(os.path.splitext(f)[0] + ".ref", "rb").read(), 0, BINS[1]))
    return cases + [(write(name, text), [], want.encode(), code, BINS[0]) for name, text, want, code in LUA]
# lua-run.slap has no buttons, so this holds button 0 from the start: btnp is true at the first frame, then after half a second 7.5 times a second
def held(_):
    if LUA_RUN.count("'buttons 0 ") != 1: return "lua.slap: expected one 'buttons 0 in the machine's first record"
    for update, want in (("_update60", "1\n31\n39\n47\n"), ("_update", "1\n16\n20\n24\n")):
        with open(f"{TMP}/{update}.p8", "w") as f: f.write(f"pico-8 cartridge\n__lua__\nn = 0\nfunction {update}() n += 1 if btnp(0) and btnp() == 1 and btn(0) and btn() == 1 and not btn(1) then printh(n) end end\n")
        r = subprocess.run([BINS[0], f"{TMP}/{update}.p8", "47" if update == "_update60" else "24"], input=LUA_RUN.replace("'buttons 0 ", "'buttons 1 "), capture_output=True, text=True, timeout=60)
        if r.returncode or not r.stdout.startswith(want + "0" * 128): return f"btnp with {update}: wanted {want!r}, got {r.stdout[:60]!r} {r.stderr[-300:]!r}"
# each limit of a Lua program, made small: what it makes, and then the steps of one frame, which start again at the next
def limits(_):
    if LUA_RUN.count("16000000 =MAX-MADE") != 1 or LUA_RUN.count("20000000 =MAX-STEPS") != 1: return "lua.slap: expected one MAX-MADE and one MAX-STEPS"
    for what, code in (("tables", "local a = {}"), ("table slots", "t[i] = i"), ("closures", "local f = function() end"), ("cells", "local a, b = i, i f = function() return a, b end"), ("captured names", "f = function() return u, v, w end"), ("strings", "local s = 'a' .. i")):
        with open(TMP + "/limit.lua", "w") as f: f.write(f"t = {{}}\nlocal u, v, w = 1, 2, 3\nfor i = 1, 2000 do {code} end")
        r = subprocess.run([BINS[0], TMP + "/limit.lua"], input=LUA_RUN.replace("16000000 =MAX-MADE", "1000 =MAX-MADE"), capture_output=True, text=True, timeout=60)
        if r.returncode != 1 or f"lua: line 3: more than 1000 {what} made" not in r.stderr: return f"a limit of 1000 {what}: exit {r.returncode} {(r.stdout + r.stderr)[-300:]!r}"
    with open(TMP + "/steps.p8", "w") as f: f.write("pico-8 cartridge\n__lua__\nfunction _draw() for i = 1, 100 do end end")
    r = subprocess.run([BINS[0], TMP + "/steps.p8", "60"], input=LUA_RUN.replace("20000000 =MAX-STEPS", "1000 =MAX-STEPS"), capture_output=True, text=True, timeout=60)
    if r.returncode or r.stderr: return f"60 frames of under 1000 steps each: exit {r.returncode} {r.stderr[-300:]!r}"
# what the writers of the libraries refuse: the libraries, a program, and the error
REFUSED = [
# no run of the suite gives it a ROM, since that needs the network once, so this is what checks its types
("uxn-refs", "", "uxn-refs: expected a name, a number of pixels and still or moves as arguments, got 0"),
("http", '"id" "a;b" 1 set-cookie', "set-cookie: the value of id, of 3 bytes, holds a byte that no cookie may: a blank"),
("http", '"id" "a\\r\\nX: y" 1 set-cookie', "set-cookie: the value of id, of 7 bytes, holds"),
("http", '"i=d" "a" 1 set-cookie', "set-cookie: expected a name of ASCII"),
("cli", '"t" "" cli "A" "" (=a =r r) cli-rest "B" "" cli-text (=b =r r) cli-arg', "cli-arg: B comes after an argument that takes the rest"),
("cli", '"t" "" cli "A" "" cli-text (=a =r r) cli-maybe "B" "" cli-text (=b =r r) cli-arg', "cli-arg: B must be there, so it can't come after A, which may be left out"),
("web", '99 status-line', "http: expected a status code from 200 to 599, got 99"),
("stats", "0.0 dup div =N [N 1.0 3.0] list median", "stats: expected finite floats, got nan"),
("stats", "1.0 0.0 div =I [{'x 1.0 'y 1.0} {'x I 'y 2.0}] list correlation", "stats: expected finite floats, got inf"),
("stats", "[1.0] list 1.5 percentile", "percentile: expected a share from 0.0 to 1.0, got 1.5"),
("random", "6 1 r-int", "r-int: expected a range that starts at or below its end"),
("random", "5000000000000000000 -5000000000000000000 r-int", "r-int: expected a range that starts at or below its end"),
("random", "5.0 1.0 r-float", "r-float: expected a low end below the high one, and a finite width, got 5.0 to 1.0"),
("random", "-1e308 1e308 r-float", "r-float: expected a low end below the high one"),
("random", "0.0 0.0 0.0 div r-float", "r-float: expected a low end below the high one"),
("url", '["a" ".." "b"] list url-path', "url-path: expected no part that is . or .., since a reader folds it away"),
("csv", "[[] list] list csv-render", "csv-render: expected at least 1 field in each row, got none in row 0"),
("json", "0.0 0.0 div je-float json-render", "json: json-render: nan is not a JSON number"),
("json", "0.0 1.0 0.0 div sub je-float json-render", "json: json-render: -inf is not a JSON number"),
("json", "[{'key \"a\" 'value je-null} {'key \"a\" 'value 1 je-int}] list je-obj", 'json: je-obj: duplicate key "a"; the parser refuses it'),
*(("midi", f"{{'other \"\" 'format 0 'division 96 'tracks [[{{'tick 0 'status 255 'type 81 'data \"abc\"}}] list] list}} {ratio} midi-stretch drop", "midi-stretch: num and den must be 1-1000000; received") for ratio in ("288230376151711745 1", "1 288230376151711745")),
("cbor", "[97 128] list (itob) map je-str cbor-render", "cbor: cbor-render: a text is not UTF-8 at byte 1"),
("xml", "\"1a\" [] list [] list xe-elem", 'xml: element name "1a" is not an XML name'),
("xml", "\"a\" [{'name \"b c\" 'value \"\"}] list [] list xe-elem", 'xml: attribute name "b c" in <a> is not an XML name'),
("xml", "\"a\" [{'name \"b\" 'value \"\"} {'name \"b\" 'value \"\"}] list [] list xe-elem", 'xml: duplicate attribute "b" in <a>; the parser refuses it'),
("formats", "{'width 2 'height 2 'pixels pile 4 (drop 0 itob push) for} () build gly-encode", "gly: gly-encode: the height is not a multiple of 4"),
("formats", "{'width 65536 'height 0 'depth 24 'pixels \"\"} tga-encode", "tga: tga-encode: a side is longer than 65535 pixels"),
("formats", "{'width 0 'height 65536 'depth 24 'pixels \"\"} tga-encode", "tga: tga-encode: a side is longer than 65535 pixels"),
*(("midi", "{'other \"\" 'format 0 'division 96 'tracks pile (pile (" + " push ".join(f"{{'tick {t} 'status {s} 'type {y} 'data {d}}}" for t, s, y, d in es) + " push) build push) build} midi-encode", "midi-encode: track 0, event " + why) for es, why in (
    ([(5, 144, 0, '"a"')], "0: 'data holds 1 bytes; status 144 takes 2"), ([(5, 144, 0, "[60 200] list (itob) map")], "0: 'data holds a byte outside 0-127"), ([(5, 192, 0, '"a"'), (3, 192, 0, '"a"')], "1: 'tick 3 is before the previous tick 5"),
    ([(0, 255, 47, '""'), (0, 192, 0, '"a"')], "1: an event follows the end-of-track event"), ([(1 << 28, 192, 0, '"a"')], "0: 'tick 268435456 is over 268435455 ticks after the previous tick 0"), ([(0, 241, 0, '""')], "0: 'status 241 is not a channel message"),
    ([(0, 127, 0, '"a"')], "0: 'status 127 is not a channel message"), ([(0, 240, 3, '"a"')], "0: 'type 3 must be 0 unless 'status is 255"), ([(0, 255, 256, '"a"')], "0: 'type 256 is outside 0-255"), ([(0, 255, 81, '"ab"')], "0: a tempo's 'data holds 2 bytes, not 3"),
    ([(0, 255, 81, "[0 0 0] list (itob) map")], "0: a tempo's 'data is 0"))),
*(("midi", f"{{'other \"\" 'format {f} 'division {d} 'tracks {t}}} midi-encode", "midi-encode: " + why) for f, d, t, why in ((2, 96, "[] list", "'format 2 is not 0 or 1"), (1, 0, "[] list", "'division 0 is outside 1-32767"), (0, 96, "[] list", "'format 0 holds one track, but 'tracks holds 0"))),
# 2^58 + 1 times 500000 wraps to 500000
*(("midi", f"{{'other \"\" 'format 1 'division 96 'tracks [[{{'tick {t} 'status 255 'type 81 'data {d}}}] list] list}} {ratio} midi-stretch", "midi-stretch: " + why) for t, d, ratio, why in ((0, '"abc"', "288230376151711745 1", "num and den must be 1-1000000"), (0, '"abc"', "1 0", "num and den must be 1-1000000"),
    (7, '"abc"', "3 1", "track 0, tick 7: tempo 6382179 times 3/1 is 19146537, outside 1-16777215"), (0, '"ab"', "3 1", "track 0, tick 0: a tempo holds 2 bytes, not 3"))),
("midi", "{'other \"\" 'format 1 'division 96 'tracks [] list} 3 1 midi-stretch", "midi-stretch: 'tracks is empty"),
*(("synth", f"{{'division {d} 'events [{{'tick {t} 'status {s} 'channel {c} 'a {a} 'b {b}}}] list}} {f} render-midi", "render-midi: " + why) for d, t, s, c, a, b, f, why in (
    (0, 0, 144, 0, 1, 1, "[] list", "expected a division of 1 to 32767 ticks a quarter note, got 0"), (32768, 0, 144, 0, 1, 1, "[] list", "expected a division of"), (96, 0, 144, 0, 1, 1, "pile (17 (drop \"\" push) for) build", "expected a font for each channel, 16 at most, got 17"),
    *((96, *cue, "[] list", "event 0 is tick " + str(cue[0])) for cue in ((-1, 144, 0, 1, 1), (1 << 32, 144, 0, 1, 1), (0, 160, 0, 1, 1), (0, 144, 16, 1, 1), (0, 144, -1, 1, 1), (0, 144, 0, 128, 1), (0, 144, 0, 1, 128), (0, 144, 0, -1, 1), (0, 144, 0, 1, -1), (0, 192, 0, 1, 1), (0, 224, 0, 16384, 0), (0, 81, 1, 1, 0), (0, 81, 0, 0, 0), (0, 81, 0, 1 << 24, 0))))),
("", "7 0 random", "random: expected at least 1, got 0"),
("", "\"x\" -1 1 read-at", "read-at: expected a place of 0 or more and 0 to 268435456 bytes, got place -1 and 1 bytes"), ("", "\"x\" 0 -1 read-at", "got place 0 and -1 bytes"), ("", "\"x\" 0 268435457 read-at", "got place 0 and 268435457 bytes"),
("", "1899 11 31 calendar", "calendar: expected a day in the years 1900 to 9999, got year 1899, month 11 (0 is January), day 31"),
("", "9999 11 32 calendar", "calendar: expected a day in the years 1900 to 9999, got year 9999, month 11 (0 is January), day 32"),
("", "2026 0 99999999999 calendar", "calendar: expected a day in the years 1900 to 9999"),
]
def refused(c):
    libs, code, want = c
    r = subprocess.run([BINS[0]], input=(harness.source(libs) if libs else "") + "\n" + code, capture_output=True, text=True, timeout=60)
    if r.returncode != 1 or want not in said(r.stderr): return f"{code}: wanted {want!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-400:]!r}"
def program(c):
    name, args, want, code = c
    window = ["--headless"] * ("rect" in harness.source(name)); out = []
    for b in BINS:
        with open(harness.home(name)) as f: out.append(subprocess.run([b, *window, *args], stdin=f, capture_output=True, text=True, timeout=60))
    for r in out:
        if r.returncode != code or (code == 0 and r.stderr) or want not in (said(r.stderr) if code else r.stdout): return f"{name}: wanted {want!r}, got {(r.stdout + r.stderr)[:600]}"
# uxn-sdl.slap without a window: a ROM, what is done to the shell at tick tf, and what it all prints
PAINT = "a0 00 05 80 28 37 a0 00 06 80 2a 37 80 41 80 2e 17 00"  # pixel 5, 6
SLOW = "a0 40 00 a0 00 01 39 26 1d 20 ff f7 22"  # counts down from 0x4000, so it takes more than one tick
SHELL = [
# enter presses Start and types a 13: the Controller vector ors each key into address 0
("enter", "a0 01 07 80 80 37 00 80 00 10 80 83 16 1d 80 00 11 00", "tf 2 eq (13 key-down (130 dev-at swap) 'm edit swap print 0 show-mem) when", "8\n13\n"),
# the pixel that a key paints between ticks 2 and 3 is drawn at tick 3
("key", "a0 01 07 80 80 37 00 " + PAINT, "tf 2 eq (65 type-key \"typed\" print) when", "typed\n[10 12 2 2 0]\n"),
# the Screen vector takes 163,840 steps, so it paints at ticks 2, 4 and 6. A key meanwhile runs the Controller vector afterwards
("slow", "a0 01 14 80 20 37 a0 01 0d 80 80 37 00 80 83 16 80 00 11 00 a0 80 00 a0 00 01 39 26 1d 20 ff f7 22 " + PAINT, "tf 2 eq (65 type-key) when tf 5 eq (0 show-mem) when", "[10 12 2 2 0]\n[10 12 2 2 0]\n65\n[10 12 2 2 0]\n"),
# a slow Controller vector still reads its key at the end, and the port is 0 after it
("slow-key", "a0 01 07 80 80 37 00 " + SLOW + " 80 83 16 80 00 11 00", "tf 1 eq (65 type-key) when tf 5 eq (0 show-mem (131 dev-at swap) 'm edit swap print) when", "65\n0\n"),
# one that prints its key first, then takes its time: a button meanwhile runs it again with no key
("key-then-button", "a0 01 07 80 80 37 00 80 83 16 80 30 1d 80 18 17 " + SLOW + " 00", "tf 1 eq (65 type-key) when tf 2 eq (122 key-down) when", "q0"),
# a click and two keys inside one slow Screen vector all arrive, in order
("burst", "a0 01 1a 80 80 37 a0 01 13 80 90 37 a0 01 27 80 20 37 00 80 96 16 80 18 17 00 80 82 16 80 18 17 80 83 16 80 18 17 00 " + SLOW + " 00",
 "tf 1 eq (1 click 0 click 65 type-key 66 type-key 122 key-down 122 key-up) when", "\x01\x00\x00A\x00B\x01\x00\x00\x00"),
# moves that wait join into one, but never into a click: the Mouse vector prints x and its state
("drag", "a0 01 0d 80 90 37 a0 01 20 80 20 37 00 80 93 16 80 30 18 80 18 17 80 96 16 80 30 18 80 18 17 00 " + SLOW + " 00",
 "tf 1 eq (2 to-x 4 to-x 6 to-x 1 click 8 to-x 10 to-x) when", "303151"),
# a held button repeats, but one repeat at most waits for a slow Controller vector
("held-slow", "a0 01 07 80 80 37 00 80 30 80 18 17 " + SLOW + " 00", "tf 1 eq (6 (drop 122 key-down) for) when", "00"),
("held-fast", "a0 01 07 80 80 37 00 80 30 80 18 17 00", "tf 1 eq (3 (drop 122 key-down) for) when", "000"),
# a move after a finished one is its own event
("hover", "a0 01 07 80 90 37 00 80 93 16 80 30 18 80 18 17 80 96 16 80 30 18 80 18 17 00", "tf 1 eq (2 to-x 4 to-x 1 click) when", "102021"),
("key-ends", "a0 01 07 80 80 37 00 00", "tf 1 eq (65 type-key (131 dev-at swap) 'm edit swap print) when", "0\n"),
("console", "80 68 80 18 17 80 69 80 18 17 00", "", "hi"),
]
def shell_source(driver, end):
    text = harness.source("uxn-sdl"); last = "(react) events) build drop"
    assert text.count(last) == 1 and len(re.findall(r"\brect\b", text)) == 1
    head, main = re.sub(r"\brect\b", "paint", text).split("{'m rom-arg boot")
    return "('c let 'h let 'w let 'y let 'x let [x y w h c] print) 'paint let\n" + head + """
('a let (a mrd swap) 'm edit swap print) 'show-mem let  ('x let {'x x 'y 0} move-to) 'to-x let
{'m rom-arg boot""" + main.replace(last, "(event (fail) else {'tick ('tf let tf 'tick tag react " + driver + " tf 6 lt) 'resize ('resize tag react true) '_ (true)} case) () while) build " + end)
def euler(n):
    text = open(f"examples/euler/{n}.slap").read(); want = re.search(r"Answer: (-?\d+)", text)[1] + "\n"
    r = subprocess.run([BINS[0]], input=text, capture_output=True, text=True, timeout=60)
    if (r.returncode, r.stdout, r.stderr) != (0, want, ""): return f"euler {n}: wanted {want!r}, got {(r.stdout + r.stderr)[-400:]!r}"
def shell(c):
    name, rom, driver, want = c
    with open(f"{TMP}/shell-{name}.rom", "wb") as f: f.write(bytes.fromhex(rom))
    for b in BINS:
        r = subprocess.run([b, "--headless", f"{TMP}/shell-{name}.rom"], input=shell_source(driver, "drop"), capture_output=True, text=True, timeout=60)
        out = re.sub(r"\[0 \d+ 640 2 0\]\n", "", r.stdout)  # the first tick draws every row
        if (r.returncode, out, r.stderr) != (0, want, "") or r.stdout.count(" 640 2 0]") != 240: return f"uxn-sdl {name}: wanted {want!r}, got {(r.stdout + r.stderr)[-400:]!r}"
# a program with a window, run without one: what happens at which tick, and a hash of what every tick shows, of what it prints and
# of the files that it was given.
# To keep a run short, a part of a program gives way to another: [(part, other)]
UP, RIGHT, DOWN, LEFT, PAGE_UP, PAGE_DOWN = 1073741906, 1073741903, 1073741905, 1073741904, 1073741899, 1073741902
WINDOWS = [
("gradient", [], [], 3, [(1, "resize", 100, 50), (2, "resize", 0, 0)], "ba329f9d66b8b7e2"),
("ant", [], [], 12, [(4, "resize", 0, 0), (8, "resize", 1920, 1080)], "bbbc878431be02b3"),
("life", [], [], 16, [(2, "mousedown", 10, 10), (3, "mousemove", 40, 12), (5, "mouseup", 10, 10), (6, "mousemove", 70, 12), (9, "resize", 0, 0), (11, "resize", 1920, 1080), (12, "mousedown", 639, 479), (13, "mousemove", 640, 481), (14, "mousemove", -1, 5)], "c9368fa0174dd30f"),
("dots", [], [], 60, [(3, "mousemove", 300, 200), (15, "resize", 0, 0), (16, "resize", 200, 300), (17, "mousemove", 170, 260), (24, "mousemove", 20, 30), (30, "mousemove", 185, 285), (36, "mousemove", 100, 150), (40, "mousemove", 5000, 300)], "ecc93114be8572b8"),
# it eats four times, bites itself, and then runs out of the board on each side
("snake", [], [], 579, [(1, "resize", 120, 100), (3, "keydown", UP), (9, "keydown", LEFT), (27, "keydown", DOWN), (33, "keydown", RIGHT), (37, "keydown", LEFT), (51, "keydown", UP), (63, "keydown", LEFT), (75, "keydown", DOWN), (93, "keydown", RIGHT),
 (111, "keydown", UP), (117, "keydown", RIGHT), (123, "keydown", DOWN), (129, "keydown", LEFT), (150, "keydown", UP), (225, "keydown", RIGHT), (333, "keydown", UP), (441, "keydown", DOWN), (549, "keydown", UP), (555, "keydown", LEFT)], "8d8258b267448564"),
("fish", [], [], 70, [(i, "mousemove", x, y) for i, (x, y) in enumerate([(320, 240), (100, 100), (550, 90), (500, 400), (200, 380), (330, 60), (60, 300), (420, 200)] * 3)] + [(60, "resize", 0, 0), (64, "resize", 1920, 1080)], "d29b37ae2a48ee48"),
# the predator comes at tick 500, and again from another side
("flock", [], [("'t 0", "'t 495")], 60, [(1, "mousemove", 320, 240), (50, "resize", 0, 0), (54, "resize", 1920, 1080)], "91e9825b7fa0d462"),
("flock", [], [("'t 0", "'t 994")], 60, [(8, "mousemove", 300, 430)], "8422e07f3d3230ee"),
("maze", [], [], 6, [(2, "keydown", 65), (3, "resize", 200, 100), (4, "resize", 0, 0)], "659ad0034690ffc5"),
("raycast", [], [], 90, [(1, "keydown", UP), (7, "keyup", UP), (8, "keydown", 100), (14, "keyup", 100), (15, "keydown", LEFT), (22, "keyup", LEFT), (23, "keydown", DOWN), (29, "keyup", DOWN), (30, "keydown", 97), (36, "keyup", 97), (37, "keydown", RIGHT),
 (50, "keyup", RIGHT), (51, "keydown", 115), (57, "keyup", 115), (58, "keydown", 119), (76, "resize", 0, 0), (80, "resize", 1920, 1080)], "3c34adb28e9741e7"),
("zoom", [], [("640 =W", "64 =W"), ("120 =DEEP", "3 =DEEP")], 32, [(26, "resize", 0, 0), (28, "resize", 300, 100)], "12f49a0bd0a39ea4"),
("chip8", [], [], 12, [(3, "keydown", 119), (6, "keyup", 119), (7, "keydown", 97), (9, "resize", 0, 0), (10, "resize", 1920, 1080)], "1314a8ea2634d03c"),
# it draws a 0 at a random place, and beeps for half a second
("chip8", ["beep.ch8"], [], 35, [(20, "resize", 300, 100)], "4d51eaa493e42215"),
("fonts", [], [], 14, [(1, "keydown", UP), (2, "keydown", DOWN), (3, "keydown", DOWN), (4, "text", "a word~\u00e9\t"), (5, "keydown", 8), (6, "keydown", DOWN), (7, "keydown", 127), (8, "keydown", 65), (10, "resize", 0, 0), (11, "resize", 300, 300)] + [(12, "keydown", DOWN)] * 50, "e5f06c63e71622d3"),
# each kind of change saves, so each of them comes last once
("scratch", ["pad1"], [], 40, [(1, "keydown", 13), (2, "text", "A line that is long enough to run past the right edge of the window, so that it wraps. \u00e9 is left out"), (3, "keydown", LEFT), (4, "keydown", 8),
 (5, "mousedown", 100, 50), (6, "keydown", 127), (7, "keydown", 13), (8, "keydown", RIGHT), (9, "text", "x"), (10, "mousedown", 100, 5), (34, "resize", 0, 0), (36, "resize", 200, 100)], "4b5bbcedb8ea0ecd"),
("scratch", ["pad2"], [], 6, [(1, "mousedown", 30, 45), (3, "text", "typed~\t")], "9595d156740edf95"),
("scratch", ["pad3"], [], 6, [(1, "mousedown", 30, 45), (3, "keydown", 13)], "2e71f5b22fab12bb"),
("scratch", ["pad4"], [], 6, [(1, "mousedown", 600, 400), (2, "keydown", RIGHT), (3, "keydown", LEFT), (4, "keydown", 8)], "98f42d50e4f03d32"),
("scratch", ["pad5"], [], 6, [(1, "mousedown", 0, 24), (2, "keydown", LEFT), (3, "keydown", 8), (4, "keydown", 127)], "5bbf8ef26f548145"),
("cal-app", ["cal.cbor"], [], 46, [(1, "resize", 200, 150), (2, "keydown", 13), (3, "text", "Hi\u00e9"), (4, "keydown", 8), (5, "keydown", 13), (6, "keydown", 13), (7, "text", "a line too long for the window"), (9, "keydown", 27), (10, "text", "no"),
 (11, "keydown", 13), (12, "keydown", 13), (13, "keydown", RIGHT), (14, "keydown", 120), (15, "keydown", 108), (16, "keydown", DOWN), (17, "keydown", 106), (18, "keydown", 110), (19, "keydown", UP), (20, "keydown", 107), (21, "keydown", LEFT), (22, "keydown", 104), (23, "keydown", 112), (24, "keydown", 112),
 (25, "resize", 0, 0), (27, "resize", 700, 900), (28, "keydown", 116), (29, "keydown", 120), (29, "keydown", 120), (29, "keydown", 120), (30, "keydown", 13), (31, "keydown", 8), (32, "text", "x")] + [(i, "keydown", 13) for i in range(33, 44)] + [(44, "text", "last"), (45, "keydown", 13)], "54eadf4024faa877"),
("book-app", ["book.cbor", "book.txt"], [], 60, [(1, "resize", 300, 200), (3, "keydown", 32), (4, "keydown", 108), (5, "keydown", 106), (6, "keydown", RIGHT), (7, "keydown", DOWN), (8, "keydown", PAGE_DOWN), (9, "keydown", 65), (10, "keydown", 98), (11, "keydown", 104),
 (12, "keydown", 107), (13, "keydown", LEFT), (14, "keydown", UP), (15, "keydown", PAGE_UP), (16, "keydown", 103), (17, "keydown", 98), (18, "resize", 0, 0), (19, "resize", 1920, 1080), (20, "keydown", 32), (21, "resize", 150, 90)] + [(i, "keydown", 32) for i in range(22, 50)] + [(50, "resize", 400, 100), (52, "keydown", 98), (54, "keydown", 98), (56, "keydown", 98)], "9d7942707b105f00"),
("audio-app", ["audio.cbor", "songs"], [], 48, [(1, "keydown", 32), (5, "keydown", DOWN), (6, "keydown", 13), (8, "keydown", 107), (10, "keydown", 32), (12, "keydown", 32), (24, "resize", 1300, 800), (25, "keydown", 106), (26, "keydown", UP), (28, "resize", 300, 108), (29, "keydown", DOWN), (30, "keydown", 106),
 (31, "keydown", 106), (32, "keydown", 106), (33, "keydown", 65), (34, "keydown", 13), (39, "keydown", 107), (40, "keydown", UP), (41, "resize", 0, 0), (42, "resize", 90, 40)], "56ccd0642ffe226a"),
("audio-app", ["new.cbor", "songs"], [], 14, [(1, "keydown", 106), (1, "keydown", 106), (2, "keydown", 13)], "22b5803a639012c8"),
("midi-app", ["song.cbor", "song.mid", "pz.sf2"], [], 12, [(1, "keydown", 97), (2, "text", "b"), (3, "keydown", DOWN), (4, "resize", 1300, 800), (5, "text", "p"), (6, "text", "G"), (6, "text", "A"), (7, "text", "r"), (7, "text", "f"), (7, "text", "s"), (7, "text", "h"), (8, "text", "b"), (9, "text", "H"), (9, "keydown", UP), (10, "resize", 90, 40)], "249f08fb2315830a"),
("midi-app", ["kept.cbor"], [], 4, [(1, "text", "p"), (2, "text", "b")], "50d8017491065154"),
("feed-app", ["feeds.cbor", "a.com", "sample.xml", "b.org", "atom.xml", "c.net", "sample.xml"], [("host path https-get", "{'status 200 'headers [] list 'body path read (fail) else 'whole true} 'ok tag")], 16,
 [(1, "keydown", DOWN), (1, "keydown", 106), (2, "keydown", 13), (3, "resize", 200, 100), (4, "keydown", 106), (4, "keydown", 106), (5, "keydown", UP), (6, "keydown", 27), *[(7, "keydown", 106)] * 9, (8, "keydown", 107), *[(9, "keydown", UP)] * 20, (10, "keydown", 1073741912), (11, "keydown", 107), *[(12, "keydown", 106)] * 40, (13, "resize", 90, 300), (14, "resize", 900, 300), (15, "keydown", 27)], "4514840cb4a41f05"),
("feed-app", ["none.cbor", "a.com", "none.xml"], [("host path https-get", "{'status 200 'headers [] list 'body path read (fail) else 'whole true} 'ok tag")], 3, [(1, "keydown", DOWN), (1, "keydown", 13)], "91c576f5f392ab39"),
("lua-sdl", ["keys.p8"], [], 9, [(1, "resize", 300, 200), (1, "keydown", RIGHT), (1, "keydown", 122), (3, "keyup", RIGHT), (3, "keydown", DOWN), (3, "keydown", 97), (4, "resize", 100, 140), (5, "keydown", 120), (6, "keyup", 122), (7, "keydown", LEFT), (7, "keydown", UP)], "d166dc22dcb4e6e8"),
("lua-sdl", ["held.p8"], [], 45, [(2, "keydown", LEFT)], "d00398b85d10d221"),
("clock-app", [], [], 12, [(2, "keydown", 32), (4, "keydown", 114), (6, "keydown", 65), (8, "resize", 0, 0), (10, "resize", 200, 90)], "6b5b97e6645de7bc"),
]
def window(c):
    files, args, parts, frames, script, want = c
    text = harness.source(files)
    for part, other in parts:
        assert text.count(part) == 1, part
        text = text.replace(part, other)
    text = re.sub(r"\bmillis\b", "7", re.sub(r"\bdatetime\b", "2026 9 23 calendar", text))
    r = subprocess.run([BINS[1], "--headless", *args], input=text, cwd=TMP, env=dict(os.environ, SHOTS=str(frames), EVENTS="".join(" ".join(map(str, e)) + "\n" for e in script) + "\n"), capture_output=True, text=True, timeout=60)
    got = hashlib.sha256(r.stdout.encode() + b"".join(open(f"{TMP}/{a}", "rb").read() for a in args if os.path.isfile(f"{TMP}/{a}"))).hexdigest()[:16]; shots = r.stdout.count("shot ")
    if r.returncode or r.stderr or shots != frames or got != want: return f"{files} {' '.join(args)}: exit {r.returncode}, {shots} of {frames} ticks shown, {len(set(re.findall('shot .*', r.stdout)))} of them different, hash {got}, not {want} {r.stderr[-500:]}"
# the demo's blob moves in a window of an odd size. The rectangles, painted here, must show the machine's own screen
def drawn(w, h):
    source = shell_source(f"tf 1 eq ({{'w {w} 'h {h}}} 'resize tag react 1073741903 key-down) when", "'end let end 'm at 'shade at print end 'm at 'px at (btoi 48 add itob) map print")
    r = subprocess.run([BINS[0], "--headless"], input=source, capture_output=True, text=True, timeout=60)
    if r.returncode: return f"uxn-sdl in {w} by {h}: {r.stderr[-400:]}"
    *rects, shade, px = r.stdout.split("\n")[:-1]; shade = eval(shade.replace(" ", ",")); window = [[None] * 640 for _ in range(480)]
    for q in rects:
        x, y, rw, rh, c = map(int, q[1:-1].split())
        for j in range(max(y, 0), min(y + rh, 480)): window[j][max(x, 0):x + rw] = [c] * (min(x + rw, 640) - max(x, 0))
    dw, dh = (w, w * 240 // 320) if w * 240 <= h * 320 else (h * 320 // 240, h); ox, oy = (w - dw) // 2, (h - dh) // 2
    # source pixel i fills the window's columns from i*dw/320 up to (i+1)*dw/320
    cols = [i for i in range(320) for _ in range(i * dw // 320, (i + 1) * dw // 320)]; rows = [i for i in range(240) for _ in range(i * dh // 240, (i + 1) * dh // 240)]
    for j, sy in enumerate(rows):
        want = [shade[int(px[76800 + sy * 320 + sx]) or int(px[sy * 320 + sx])] for sx in cols]
        if window[oy + j][ox:ox + dw] != want: return f"uxn-sdl in {w} by {h}: row {oy + j} shows something else than the machine's row {sy} {r.stderr[-300:]}"
    if len(set(px)) < 2 or len(rects) < 500: return f"uxn-sdl in {w} by {h}: drew nothing"
# a tic80 cart in a window: its rectangles rebuild TIC-80's own render, each colour as the grey of its palette's
SWEETIE = "1a1c2c5d275db13e53ef7d57ffcd75a7f07038b76425717929366f3b5dc941a6f673eff7f4f4f494b0c2566c86333c57"
def cart_drawn(c):
    name, w, h, scale = c; text = harness.source("lua-sdl"); last = "((react) events) build drop"; path = f"tests/tic80/{name}.lua"; cart = open(path).read()
    if text.count(last) != 1 or text.count(" grey rect end") != 1: return "lua-sdl.slap: expected one rect and one loop"
    head, tail = text.replace(last, f"(event (fail) else drop {re.search('^-- frames: ([0-9]+)$', cart, re.M)[1]} (drop (frame) 'm edit) for draw) build drop").replace(" grey rect end", " grey paint end").rsplit("-- each run of one grey", 1)
    r = subprocess.run([BINS[0], "--headless", path], input=head + "(=c =rh =rw =y =x [x y rw rh c] list print) =paint\n--" + tail.replace("'w 0 'h 0", f"'w {w} 'h {h}"), capture_output=True, text=True, timeout=60)
    if r.returncode: return f"lua-sdl {name} in {w} by {h}: {r.stderr[-400:]}"
    window = [[None] * w for _ in range(h)]
    for q in re.findall(r"^\[(\d+) (\d+) (\d+) (\d+) (\d)\]$", r.stdout, re.M):
        x, y, rw, rh, c = map(int, q)
        for j in range(y, y + rh): window[j][x:x + rw] = [c] * rw
    own = re.search(r"^-- <PALETTE>\n-- 000:(\w{96})", cart, re.M); rgb = bytes.fromhex(own[1] if own else SWEETIE)
    luma = [299 * rgb[i] + 587 * rgb[i + 1] + 114 * rgb[i + 2] for i in range(0, 48, 3)]; grey = [min(3, sum(m < l for m in luma) * 4 // 16) for l in luma]
    px = [[grey[int(d, 16)] for d in row] for row in open(f"tests/tic80/{name}.ref").read().split("\n")[-137:-1]]; left, top = (w - 240 * scale) // 2, (h - 136 * scale) // 2
    want = [[px[(y - top) // scale][(x - left) // scale] if 0 <= x - left < 240 * scale and 0 <= y - top < 136 * scale else None for x in range(w)] for y in range(h)]
    if window != want: return f"lua-sdl {name} in {w} by {h}: {sum(a != b for p, q in zip(window, want) for a, b in zip(p, q))} pixels differ from TIC-80's {r.stderr[-300:]}"
# btn and btnp in a window say what they say in TIC-80 when the same buttons go down in the same frames
def pads(_):
    text = open("tests/tic80/pads.lua").read(); script, before = [], 0
    for at, now in re.findall(r"(\d+):(\d+)", re.search("^-- pads: (.*)$", text, re.M)[1]):
        script += [f"{int(at) - 1} {'keydown' if int(now) >> i & 1 else 'keyup'} {k}\n" for i, k in enumerate((UP, DOWN, LEFT, RIGHT, 122, 120, 97, 115)) if (int(now) ^ before) >> i & 1]; before = int(now)
    r = subprocess.run([BINS[1], "--headless", "tests/tic80/pads.lua"], input=harness.source("lua-sdl"), env=dict(os.environ, SHOTS=re.search("^-- frames: ([0-9]+)$", text, re.M)[1], EVENTS="".join(script)), capture_output=True, text=True, timeout=60)
    got = re.sub("^shot .*\n", "", r.stdout, flags=re.M); want = "".join(open("tests/tic80/pads.ref").read().splitlines(True)[:-136])
    if r.returncode or got != want: return f"pads.lua: exit {r.returncode}, first difference {next((p for p in zip(got.split(chr(10)), want.split(chr(10))) if p[0] != p[1]), 'none')} {r.stderr[-300:]}"
# what chip8.slap refuses: a machine that leaves its memory or its call stack, and an opcode that no CHIP-8 has
ROMS = [("2200", "chip8: 2NNN with a full call stack, 16 calls deep"), ("00ee", "chip8: 00EE with an empty call stack"), *((a, "chip8: address 4096 is past the end of memory, 4095") for a in ("afff" + b for b in ("f155", "f033", "f165", "d002"))),
    ("1fff", "chip8: address 4096 is past"), ("07" * 3585, "chip8: address 4096 is past"), *((op, f"chip8: unknown opcode 0x{op} at address 0x0200") for op in ("00ff", "01e0", "5011", "8008", "8ab9", "9011", "e000", "f0ff"))]
def bad_rom(c):
    path = f"{TMP}/{c[0][:8]}.ch8"
    with open(path, "wb") as f: f.write(bytes.fromhex(c[0]))
    r = subprocess.run([BINS[0], "--headless", path], input=harness.source("chip8"), capture_output=True, text=True, timeout=60)
    if r.returncode != 1 or c[1] not in said(r.stderr): return f"chip8 {c[0][:8]}: wanted {c[1]!r}, got exit {r.returncode} {r.stderr[-300:]!r}"
# dusk.slap without Dusk: what goes into r1 and r2, one or more instructions, and then r0, r1, r3 and the flags as N8 Z4 C2 V1, which
# go on into the next line. C's machine gave them, and the text that `dbg` prints. tests/dusk-refs.py compares the two at length
DUSK = [
("adds", "e0910002", 0xffffffff, 1, "00000000 ffffffff 00000000 6"),
("adds", "e0910002", 0x7fffffff, 1, "80000000 7fffffff 00000000 8"),
("adcs, with the carry of the line before", "e0910002 e0b10002", 0xffffffff, 0xffffffff, "ffffffff ffffffff 00000000 a"),
("subs", "e0510002", 5, 7, "fffffffe 00000005 00000000 8"),
("subs", "e0510002", 7, 7, "00000000 00000007 00000000 6"),
("sbcs after a borrow", "e0510002 e0d10002", 5, 7, "fffffffd 00000005 00000000 8"),
("rsbs", "e0710002", 5, 7, "00000002 00000005 00000000 2"),
("rscs", "e0f10002", 5, 7, "00000002 00000005 00000000 2"),
("ands", "e0110002", 0xf0f0f0f0, 0x8000ffff, "8000f0f0 f0f0f0f0 00000000 a"),
("eors", "e0310002", 0xff, 0xff, "00000000 000000ff 00000000 6"),
("orrs", "e1910002", 1, 0x80000000, "80000001 00000001 00000000 a"),
("bics", "e1d10002", 0xffff, 0xff, "0000ff00 0000ffff 00000000 2"),
("cmp, whose V is C's own", "e1510002", 0xffffffff, 0xfffffffe, "0000ff00 ffffffff 00000000 3"),
("cmp", "e1510002", 1, 2, "0000ff00 00000001 00000000 9"),
("cmp, then lt and ge", "e1510002 b3a00001 a3a00002", 0xffffffff, 0xfffffffe, "00000001 ffffffff 00000000 3"),
("cmp, then ls and hi", "e1510002 93a00002 83a00001", 2, 2, "00000002 00000002 00000000 6"),
("movs r0, r2, lsl 1", "e1b00082", 0, 0xc0000001, "80000002 00000000 00000000 a"),
("lsr 1", "e1b000a2", 0, 3, "00000001 00000000 00000000 2"),
("asr 2", "e1b00142", 0, 0x80000002, "e0000000 00000000 00000000 8"),
("ror 4", "e1b00262", 0, 0x1234567f, "f1234567 00000000 00000000 8"),
("lsl r1", "e1b00112", 0x20, 3, "00000000 00000020 00000000 6"),
("add r0, r1, 255 turned right by 8", "e28104ff", 0x1000000, 0, "00000000 01000000 00000000 6"),
("add r0, pc, 0", "e28f0000", 0, 0, "00000920 00000000 00000000 6"),
("mov r0, pc", "e1a0000f", 0, 0, "00000944 00000000 00000000 6"),
("mul", "e0000291", 0xffffffff, 3, "fffffffd ffffffff 00000000 6"),
("umull", "e0830291", 0xffffffff, 3, "fffffffd ffffffff 00000002 6"),
("smull", "e0c30291", 0xffffffff, 3, "fffffffd ffffffff ffffffff 6"),
("str r2, [r1, 4]!", "e5a12004", 0x10000, 0x89abcdef, "fffffffd 00010004 ffffffff 6"),
("ldr r0, [r1], -4", "e4110004", 0x10004, 0, "89abcdef 00010000 ffffffff 6"),
("ldrb r0, [r1, 1]", "e5d10001", 0x10004, 0, "000000cd 00010004 ffffffff 6"),
("strb, ldr", "e5c12002 e5910000", 0x10004, 0x177, "8977cdef 00010004 ffffffff 6"),
("strh, ldrh", "e1c120b0 e1d100b0", 0x10004, 0x8001beef, "0000beef 00010004 ffffffff 6"),
("ldrsh", "e1d100f0", 0x10004, 0, "ffffbeef 00010004 ffffffff 6"),
("ldrsb", "e1d100d1", 0x10004, 0, "ffffffbe 00010004 ffffffff 6"),
("ldr r0, [r1, r2]", "e7910002", 0x10000, 5, "8977beef 00010000 ffffffff 6"),
("bl over a word, and bx back", "eb000000 ea000002 e3a00007 e1a0300e e12fff13 e3a00001", 0, 0, "00000001 00000000 00000ad8 6"),
("cmp, then eq and ne", "e1510002 03a00001 13a00002", 2, 2, "00000001 00000002 00000ad8 6"),
("cmp, then cs and cc", "e1510002 23a00001 33a00002", 1, 2, "00000002 00000001 00000ad8 9"),
("cmp, then le and gt", "e1510002 d3a00003 c3a00004", 3, 3, "00000003 00000003 00000ad8 6"),
("strb r2, [r1], 1 and ldr r0, [r1, -1]!", "e4c12001 e5310001", 0x10004, 0x5a5a5a5a, "8977be5a 00010004 00000ad8 6"),
("strh r2, [r1, 2]! and ldrh", "e1e120b2 e1d100b0", 0x10004, 0x1234beef, "0000beef 00010006 00000ad8 6"),
("(/mod), r0 by r8", "e1a08002 e1a00001 f000001d e1a03008", 100, 7, "0000000e 00000064 00000002 6"),
("and of Forth's stack, then eq and ne", "e52a1004 e1a09002 f0000021 03a00001 13a00002", 0xf0, 0xf, "00000001 000000f0 00000002 6"),
("rshift of Forth's stack", "e52a1004 e1a09002 f0000027 e1a00009", 0x80000010, 3, "10000002 80000010 00000002 2"),
("ldr r0, [r1, 4]!", "e5b10004", 0x10000, 0, "beefbe5a 00010004 00000002 2"),
("(s/mod), r0 by r8", "e1a08002 e1a00001 f000001e e1a03008", 0xffffff9c, 7, "fffffff2 ffffff9c fffffffe 2"),
]
DUSK_WORDS = ("""create text $6c6c6568 , $6f , text $5 (rtype)
: double dup + ; : quad double double $12345 ;
$21 quad dbg $0 $ffffff01 addlit, $3 $12345678 imm, SYSVARS $8 + @ $8 - dup @ swap $4 - @ $7 immrot
: now [ $5 ] $6 litn ;
$64 $7 - $3 lshift $ff xor $f0 invand bool not $a swap over rot drop text c@ $41 text c! text @ nosuchword
create name $61757104 , $64 , name SYSVARS $c + @ findentry name alignhere $7 , here dbg""",
"""helloR00 00000000 R01 00000000 R02 00000000 R03 00000000 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00012345 R10 01ffeef8 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 00000084 
RS 
R00 00000000 R01 00000000 R02 00000000 R03 00000000 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeec4 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 000006c4 00000658 00000000 6c6c6541 00000068 0000000a 00000000 00000005 00000000 00000007 e2933b15 e293378d 00012345 00000084 
RS \n""")
# What the kernel's words do after a word that they ran, and C's output again. rdrop takes the place to return to off the stack, so
# the call outside ends too. select is a findselector, which puts inc2 in its own place and keeps whether it was compiled. inc2 and
# inc3 count in R02 and R03, and stack? becomes a jump to inc3. tear is immediate, so it ends a `:` inside a word
DUSK_TASKS = ("""code rdrop $e28dd004 , $e12fff1e ,
code inc2 $e2822001 , $e12fff1e , SYSVARS $c + @ $4 +
: select SYSVARS $18 + @ $9000 ! [ litn ] ; SYSVARS $c + @ $1 - dup c@ $40 + swap c!
select $9000 @ : uses select select ; uses $9000 @ dbg drop drop
: now inc2 ; SYSVARS $c + @ $1 - dup c@ $80 + swap c!
code inc3 $e2833001 , $e12fff1e , SYSVARS $c + @ $4 +
create name $61747306 , $3f6b63 , name SYSVARS $c + @ findentry $4 + swap over $8 + - $2 rshift $ffffff and $ea000000 or swap !
: checked now now inc2 ; dbg inc2
: broken $5 nosuchword dbg
: a rdrop ; : ends run1 $77 ; ends a dbg
: tear rdrop ; SYSVARS $c + @ $1 - dup c@ $80 + swap c! : names : $77 ; names c tear nosuchword dbg
a dbg""", """R00 00000000 R01 00000000 R02 00000003 R03 00000000 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000001 R10 01ffeef8 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 00000000 
RS 
R00 00000000 R01 00000000 R02 00000005 R03 00000005 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffef00 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 
RS 
R00 00000000 R01 00000000 R02 00000006 R03 00000007 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeefc R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 00000508 CPSR 00000000
PS 
RS 
R00 00000000 R01 00000000 R02 00000006 R03 00000008 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeefc R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 
RS 
callstack unwinding from underneath callword()!
R00 00000000 R01 00000000 R02 00000006 R03 0000000f R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeefc R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 
RS 
callstack unwinding from underneath callword()!
R00 00000000 R01 00000000 R02 00000006 R03 0000001e R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeef8 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 00000000 CPSR 00000000
PS 00000000 
RS 
R00 00000000 R01 00000000 R02 00000006 R03 0000001f R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeef8 R11 00000000 R12 00000000 R13 01ffff00 R14 00000000 R15 0000022c CPSR 00000000
PS 00000000 
RS 
callstack unwinding from underneath callword()!
R00 00000000 R01 00000000 R02 00000006 R03 00000021 R04 00000000 R05 00000000 R06 00000000 R07 01ffff00 
R08 00000000 R09 00000000 R10 01ffeef8 R11 00000000 R12 00000000 R13 01ffff04 R14 00000000 R15 0000022c CPSR 00000000
PS 00000000 
RS Broken stack!
""")
DUSK_STOPS = [("$40 @", "expected an address from 0x00000100 to 0x01ffffff, got 0x00000040, in the page that stays dead"), ("$7 $2000000 c!", "got 0x02000000"), ("$1ffffff $2 (rtype)", "expected bytes that end by 0x01ffffff, got 0x00000002 of them from 0x01ffffff on"), ("create name $61757104 , $64 , name $ffffff00 findentry", "expected an address from 0x00000100 to 0x01ffffff, got 0xfffffefc"), ("$fffffff0 execute", "expected the program to end with bye, got a jump to 0xfffffff0"),
    ("byefail", "expected the program to end with bye, got byefail"), ("create t $e0200392 , t execute", "expected an instruction of the machine, got 0xe0200392 at 0x"), ("create t $ef000000 , t execute", "got 0xef000000"), ("create t $f000001f , t execute", "got 0xf000001f"),
    ("create t $5a000000 , t execute", "got 0x5a000000"), ("create t $e4900004 , t execute", "got 0xe4900004"), ("create t $e3a01011 , $e1d100b0 , t execute", "expected an even address for two bytes, got 0x00000011"), ("$1 $21 lshift", "a shift by at most 32 bits, got 33"),
    ("create t $f000001d , t execute", "expected a divisor, got 0"), ("create name $69642806 , $293076 , $f0000001 name SYSVARS $c + @ findentry $4 + ! create t $f000001d , t execute", "got byefail"), ("$0 $10000 bootdrv@", "expected a sector of an fs.tar of 0 bytes, got sector 0"), ("$10000 $0 findentry", "expected a name of at least one byte")]
def dusk(b, text): return subprocess.run([b, text], input='"./examples/lib/dusk.slap" import\nargs 0 get (fail) else " bye" cat "" dusk-run', capture_output=True, text=True, timeout=60)
def dusk_runs(b):
    ldr = lambda reg, n: [0xe59f0004 | reg << 12, 0xea000000, n]  # it reads the word after the next, which a branch passes over
    words = [0xe52de004] + [w for _, ops, r1, r2, _ in DUSK for w in [*ldr(1, r1), *ldr(2, r2), *(int(o, 16) for o in ops.split()), 0xf000000b]] + [0xe49df004]
    r = dusk(b, "create t " + "".join(f"${w:x} , " for w in words) + "t execute")
    got = [" ".join(m) for m in re.findall(r"R00 (\S+) R01 (\S+) R02 \S+ R03 (\S+)[^C]*CPSR (.)", r.stdout)]
    for (name, *_, want), line in zip(DUSK, got):
        if line != want: return f"dusk, {name}: wanted {want}, got {line}"
    if r.returncode or len(got) != len(DUSK): return f"dusk: {len(got)} of {len(DUSK)} lines, exit {r.returncode} {r.stderr[-300:]!r}"
    for text, want in (DUSK_WORDS, DUSK_TASKS):
        r = dusk(b, text)
        if (r.returncode, r.stdout, r.stderr) != (0, want, ""): return f"dusk's own words: wanted {want!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-900:]!r}"
def dusk_stops(c):
    r = dusk(BINS[0], c[0])
    if r.returncode != 1 or c[1] not in said(r.stderr): return f"dusk {c[0]}: wanted {c[1]!r}, got exit {r.returncode} {r.stderr[-300:]!r}"
# the names of a program's own words: none is "(snooze)", or there are too many for the kernel's free numbers
DUSK_NAMES = [(["a", "b"], 'got 2: a b'), (["(snooze)", *"abcdefghijk"], 'expected at most 11 names with "(snooze)" among them, got 12: (snooze) a b c')]
def dusk_names(c):
    names = " ".join(f'"{n}"' for n in c[0]); r = subprocess.run([BINS[0]], input=f'"./examples/lib/dusk.slap" import "bye" "" [{names}] list (drop) dusk-with', capture_output=True, text=True, timeout=60)
    if r.returncode != 1 or c[1] not in said(r.stderr): return f"dusk-with {c[0]}: wanted {c[1]!r}, got exit {r.returncode} {r.stderr[-300:]!r}"
# Dusk's window without Dusk. A few words of Forth on the bare machine put pixels in a picture and name the ones that changed,
# and the rectangles rebuild the window: at twice the picture's size, and after a resize at a part of it. The stack then holds
# what the keyboard and the mouse gave. Each question for a key takes the events up to the next key and no more. A key that waits
# unread does not keep a (snooze) from showing the picture
DUSK_EVENTS = "".join(e + "\n" for e in ("0 resize 1300 970", "4 keydown 1073742048", "4 keydown 99", "4 keyup 99", "4 keyup 1073742048", "4 keydown 99", "4 keyup 99", "4 text ab\u00e9",
    "4 mousedown 330 250", "4 keydown 1073741906", "4 mouseup 330 250", "4 mousemove 400 300", "4 keyup 1073741882", "5 resize 200 150", "6 text z"))  # nobody asks for the z
DUSK_ASKS = ["?getnkc"] * 5 + ["(snooze) mousecb", "?getnkc", "?getnkc mousecb", "?getnkc mousecb", "?getnkc"]
DUSK_TAKES = [0x40000, 1, 0x43, 1, 0x43, 2, 0x40000, 2, 0x80000061, 1, 0, 0, 0, 0x80000062, 1, 0xab, 1, 160, 122, 1, 0x81, 2, 195, 147, 0, 0]
def dusk_source():
    text = harness.source("dusk-sdl"); files = text.index("pile (BOOT-FILES"); tar = '"/posix/fs.tar" cat whole'
    return text[:files] + 'args 1 get (fail) else ""' + text[text.index(tar, files) + len(tar):]
def dusk_grey(v):
    luma = (299 * ((v >> 11) * 255 // 31) + 587 * ((v >> 5 & 63) * 255 // 63) + 114 * ((v & 31) * 255 // 31)) // 1000
    return 0 if v == 0 else 1 if luma < 128 else 2 if luma < 213 else 3
def dusk_drawn(_):
    rng = random.Random(7); px = [[0] * 640 for _ in range(480)]; forth = ["$10000 $8000 screencb $ffffffff $a64e0 !"]  # and a word past the picture's end
    def put(x, y, two):  # a word of memory holds two pixels, and the lowest row comes first
        forth.append(f"${two:x} ${0x10000 + (479 - y) * 1280 + x * 2:x} !"); px[y][x:x + 2] = two & 65535, two >> 16
    def name(scale, x0, y0, x1, y1): forth.append(f"${scale << 28 | x0 << 21 | y0 << 14 | x1 << 7 | y1:x} $8000 ! (snooze)")  # y from below
    for y in (0, 200, 479):
        for x in (0, 2, 4, 320, 638): put(x, y, rng.choice([0xffffffff, 0x1f001f, 0x7e0, 0xf80007e0, rng.getrandbits(32)]))
    put(6, 0, 0xce99ce99)  # the last grey but one: a luminance of 209
    forth += ["(snooze)"] * 2
    for x, y in ((64, 403), (70, 404), (78, 415)): put(x, y, rng.getrandbits(32))
    put(638, 1, 0x7e0ffff); shown = [[list(r) for r in px]]; put(300, 300, 0xffffffff)
    name(3, 8, 8, 9, 9); name(4, 39, 29, 40, 30)  # the second one ends past the corner. Both leave the last pixels out, so they stay hidden
    forth += DUSK_ASKS + ["(snooze)"] * 2; shown.append([list(r) for r in px]); put(302, 250, 0xffffffff)
    forth += ["(snooze)"] * 60 + ["dbg bye"]; shown.append(px)
    source = dusk_source(); last = " s grey rect end"
    if source.count(last) != 1: return "dusk-sdl.slap: expected one rect"
    source = source.replace(last, " s grey paint end").replace("-- ===== the picture", "(=c =rh =rw =y =x [x y rw rh c] list print) =paint\n-- ===== the picture")
    r = subprocess.run([BINS[1], "--headless", "", " ".join(forth)], input=source, env=dict(os.environ, SHOTS="99", EVENTS=DUSK_EVENTS), capture_output=True, text=True, timeout=60)
    *ticks, rest = re.split(r"^shot .*\n", r.stdout, flags=re.M); w, h = 1300, 970
    def differs(px, scale):
        left, top = int((w - 640 * scale) / 2), int((h - 480 * scale) / 2)
        for y in range(h):
            row = px[(y - top) // scale] if 0 <= y - top < 480 * scale else [0]
            line = [0] * max(left, 0) + [g for v in row for g in [dusk_grey(v)] * scale][max(-left, 0):][:w] if any(row) else []
            if window[y] != line + [0] * (w - len(line)): return f"dusk-sdl: row {y} of the window of {w} by {h} shows something else than Dusk's picture {r.stderr[-300:]}"
    window = [[0] * w for _ in range(h)]; at = 0
    for tick, lines in enumerate([*ticks, rest]):
        for x, y, rw, rh, c in (map(int, q) for q in re.findall(r"^\[(-?\d+) (-?\d+) (\d+) (\d+) (\d)\]$", lines, re.M)):
            for j in range(max(y, 0), min(y + rh, h)): window[j][max(x, 0):max(min(x + rw, w), 0)] = [c] * (min(x + rw, w) - max(x, 0))
        if tick in (4, 5, len(ticks)) and (why := differs(shown[at], 2 if w == 1300 else 1)): return why + f" at tick {tick}"
        if tick in (4, 5): at += 1
        if tick == 4: w, h = 200, 150; window = [[0] * w for _ in range(h)]  # the resize came before tick 5
    takes = " ".join(f"{n:08x}" for n in reversed(DUSK_TAKES[:-1]))
    if r.returncode or at != 2 or f"PS {takes} \n" not in r.stdout: return f"dusk-sdl: exit {r.returncode}, wanted {takes} from the keyboard and the mouse, got {re.findall('PS.*', r.stdout)} {r.stderr[-300:]}"
# a Dusk that runs on and on, and never looks at the window, still ends when that is closed. Of 200 letters before, 127 wait for it
def dusk_closed(_):
    source = dusk_source(); text, last = "(event {'ok", "'no (drop (SIZE"
    if source.count(text) != 1 or source.count(last) != 1: return "dusk-sdl.slap: expected one event and one end"
    source = source.replace(text, "('wrote of 0 eq (\"" + "a" * 200 + "\" 'text tag ok) ({} no) if {'ok").replace(last, "'no (drop 'wrote of print (SIZE")
    r = subprocess.run([BINS[0], "--headless", "", "create t $eafffffe , t execute"], input=source, capture_output=True, text=True, timeout=10)
    if (r.returncode, r.stdout, r.stderr) != (0, "127\n", ""): return f"dusk-sdl, closed while Dusk is busy: exit {r.returncode} {(r.stdout + r.stderr)[-300:]!r}"
# slap.slap, the checker and the interpreter in slap: it passes expect.slap, knows each word of the language, runs itself, and says where a program is wrong
SELF = """'odd? [int] [bool] effect
[int] [bool] (=n n 0 eq (true) (n 1 sub odd?) if) effect 'even? let (=n n 0 eq (false) (n 1 sub even?) if) 'odd? let 10 even? print
{'name "Ann" 'age 41} =ann ann (inc) 'age edit (inc) 'age edit print ann print 2 slots 1 push =s s 2 push print s print
["bb" "a"] list (=b =a a len b len lt) sort print (=n (n add)) =adder 5 3 adder apply print
{'n 1} (=r r (inc) 'n edit print r print) apply 2 slots 1 push (=z z 2 push print z print) apply {'n 1} dup (inc) 'n edit print print 3 0 div
"""
SELF_OUT = "true\n{'age 43 'name \"Ann\"}\n{'age 41 'name \"Ann\"}\n[1 2]\n[1]\n[\"a\" \"bb\"]\n8\n{'n 2}\n{'n 1}\n[1 2]\n[1]\n{'n 2}\n{'n 1}\n"
# what slap.slap once had wrong: each is a program and what it prints, as in RUNS
SELF_RUNS = [
    ("'inc-2 (2 add) def 1 inc-2 print 'fact [int] [int] (=n n 2 lt (1) (n n dec fact mul) if) effect def 5 fact print 5 ('near (1 add) def near) apply print {'def 3} .def print [1 2] list 'twice [int] [int] (2 mul) effect def (twice) map print", "3\n120\n6\n3\n[2 4]\n"),
    ("'width 640 def 'height 600 40 add def width height sub print 'kind 'box def kind print 'r {'x 1} def 'y r .x inc def y print 5 (=v 'w v v mul def w) apply print", "0\n'box\n2\n25\n"),
    ("{'a [1 2]} =r r () build .a 9 0 put (fail) else drop print r print", "[9 2]\n{'a [1 2]}\n"),
    ("pile (7 push 0 ref (fail) else =r view 0 ref (fail) else =q drop 9 (=n [n n] list drop n push) for 0 ref (fail) else =s view 0 ref (fail) else =t drop view 1 ref (fail) else =u drop r q eq print q s eq print r t eq print q t eq print t u eq print) build len print", "true\ntrue\ntrue\ntrue\nfalse\n10\n"),
    ("[5 #a 5 #b 5 #c] list ({'a [int] [int] (1 add) effect 'b (2 add) '_ (9)} case print) each", "6\n7\n9\n"),
    ("'f [int] [int] effect 'g [int] [int] effect (f g) =h (1 add) =f (2 mul) =g 3 h print", "8\n"),
    ("(10 =c 'g [int] [int] effect (g) =h 5 =x (=n c n add) =g 1 h x add print) apply", "16\n"),
    ("'g [int] [int] effect (g) =h \"./slap-lib.slap\" import (1 add) =g 1 h lib print print", "7\n2\n"),
    ("'x =cell {'x 5} (dup 1 add) cell ask print print", "6\n{'x 5}\n"),
    ("'age =field \".//slap-lib.slap\" import lib 5 field let age print print", "5\n7\n")]
SELF_LIB = "(1 =field 'g [int] [int] effect (g) =lib-h (3 add) =g field lib-h 3 add) =lib"
with open(f"{TMP}/slap-lib.slap", "w") as f: f.write(SELF_LIB)
# what stops a program that is well typed
SELF_STOPS = [("[1 2] list\n 5 get (fail) else print", "line 2: fail got {'of 2 'place 5}"), ("3 0 mod print", "line 1: mod: 3 by 0"), ("-9223372036854775808 -1 quot print", "line 1: div: -9223372036854775808 by -1"),
    ("pile (\"ab\" append view 0 ref (fail) else =r drop r r eq print) build drop", "line 1: eq: slap.slap can't compare refs into a text"), ("1899 0 1 calendar print", "line 1: calendar: expected a day in the years 1900 to 9999, got year 1899"), ("2024 0 213503982334 calendar print", "line 1: calendar: expected a day in the years 1900 to 9999, got year 2024"), ("2024 0 1 0 0 2147483648 utc-posix print", "line 1: utc-posix: expected a time in the years 1900 to 9999, got year 2024"), ("0 entropy print", "line 1: entropy: expected 1 to 256 bytes, got 0"), ("80 listen (fail) else close", "line 1: listen: slap.slap has no windows, sound or sockets, and no words for the system")]
# a sample of the refusals, without those for a limit that only slap.c has
SELF_REFUSED = [i for i in range(5, len(C), 17) if C[i][1] and "more than" not in C[i][1]]
def in_slap(name, text, *args, within=()):
    path = f"{TMP}/slap-{name}.slap"
    with open(path, "w") as f: f.write(harness.given(text))
    with open("examples/slap.slap") as f: r = subprocess.run([BINS[0], *within, path, *args], stdin=f, capture_output=True, text=True, timeout=60)
    return r.returncode, r.stdout, r.stderr
def slap_expects(_):
    with open("tests/expect.slap") as f: got = in_slap("expect", f.read(), "hello", "world", TMP + "/expect-in-slap")
    if got != (0, "expect-ok\n", ""): return f"slap.slap on expect.slap: {got[0]} {(got[1] + got[2])[-500:]!r}"
def slap_words(_):
    with open("slap.c") as f: c = f.read()
    with open("examples/lib/source.slap") as f: source = f.read()
    names = re.findall(r'X\(\w+, "([^"]+)"', c[c.index("#define WORDS(X)"):c.index("static const char *words[]")]); prelude = c[c.index("static const char *PRELUDE ="):c.index("static void loops(")]
    words = [w for w in names if w not in ("let", "at", "edit", "set", "with", "tag")] + [w for w in re.findall(r"\) =([\w-]+)(?=  |\\n)", prelude)]
    got = in_slap("words", " ".join(f"({'pile () ' * (w == 'build')}{w}) =its-{i}" for i, w in enumerate(words)) + ' "known" print')
    if len(words) < 120 or got != (0, "known\n", ""): return f"slap.slap does not know each of the {len(words)} words: {(got[1] + got[2])[-500:]!r}"
    # the types that it gives them are those of slap.c
    macro = lambda m: re.search(r"#define " + m + r'(?:\(t\))? (".*")', c)[1]; text = c[c.index("#define WORDS(X)"):c.index("#define X(id, name, type)")]
    for m in ("OR_NO", "AT_PLACE"): text = re.sub(m + r"\((\"[^\"]*\")\)", lambda x: macro(m).replace(" t ", " " + x[1] + " "), text)
    for m in ("CAN_PUT", "DAY"): text = re.sub(r"\b" + m + r"\b", lambda x: macro(m), text)
    types = {n: "".join(re.findall(r'"([^"]*)"', t)) or "[] []" for n, t in re.findall(r'X\(\w+, "([^"]+)", ((?:"[^"]*"\s*)+)\)', text)}; its = re.sub(r"\s+", " ", source[source.index('"swap [] []'):source.index('" =WORD-TYPES')])
    for n, t in types.items():
        if not re.search(r'[" ]' + re.escape(f"{n} {t}") + r"(?= |$)", its): return f"slap.slap has another type for {n} than slap.c, which has {t}"
    # its text of the language is that of slap.c
    said_so = lambda text: re.sub(r"\\(.)", lambda m: {"n": "\n"}.get(m[1], m[1]), text)
    flat = lambda text: re.sub(r"\s+", " ", text)
    there = flat(said_so("".join(re.findall(r'^ *"(.*)"', re.sub(r"/\*.*?\*/", "", c[c.index("*PRELUDE ="):c.index(";\nstatic void loops")], flags=re.S), re.M))))
    for part in re.split(r"  |\n", said_so(source[source.index('\n"(') + 2:source.index('" =LANGUAGE')])):
        if flat(part).strip() not in there: return f"slap.slap has its own text of a word of slap.c's PRELUDE: {part[:300]!r}"
def slap_self(_):
    for within in ((), ("examples/slap.slap",)):
        got = in_slap(f"self{len(within)}", SELF, within=within)
        if got[:2] != (1, SELF_OUT) or "line 5: div: 3 by 0" not in got[2]: return f"slap.slap, {len(within) + 1} deep: wanted {SELF_OUT!r}, got {got[0]} {(got[1] + got[2])[-700:]!r}"
# its checker refuses a program in the words of slap.c. tests/checker-refs.py goes over all of them, and every example
def slap_refuses(i):
    path = f"{TMP}/slap-refused{i}.slap"; text = harness.given(C[i][0])
    with open(path, "w") as f: f.write(text)
    want = subprocess.run([BINS[0], "--check", "--run", path], capture_output=True, text=True, timeout=60).stderr.split("\n\n")[0].removeprefix("-- ")
    with open("examples/slap.slap") as f: r = subprocess.run([BINS[0], path], stdin=f, capture_output=True, text=True, timeout=60)
    # some are refused only by the run
    if r.returncode != 1 or (want not in r.stderr and want != "type check passed\n"): return f"slap.slap on {C[i][0][:300]!r}: wanted {want!r}, got {r.returncode} {(r.stdout + r.stderr)[-500:]!r}"
def slap_runs(case):
    text, want = case; got = in_slap(f"run{SELF_RUNS.index(case)}", text)
    if got != (0, want, ""): return f"slap.slap on {text!r}: wanted {want!r}, got {got[0]} {(got[1] + got[2])[-500:]!r}"
def slap_stops(case):
    text, want = case; got = in_slap(f"stop{SELF_STOPS.index(case)}", text)
    if got[0] != 1 or want not in got[2]: return f"slap.slap on {text!r}: wanted {want!r}, got {got[0]} {got[2][-500:]!r}"
# a C stack of 1 MB runs a program, and names a value that is nested too deep for it
# what names the call that lies too deep passes over the words once, whatever their order. It once took a pass for each word
def deep_words(_):
    n = 1500; code = DEEP + "'h [int] [int] effect () 'h let 'v0 [int] [int] effect () 'v0 let " + "".join(f"'v{i+1} [int] [int] effect (pile (1 h push) build drop v{i}) 'v{i+1} let " for i in range(n)) + "1 " + " ".join(f"v{i}" for i in range(n + 1)) + " drop " + "pile (" * 13 + "1 g drop" + ") build drop" * 13
    r = subprocess.run([BINS[0], "--check"], input=code, capture_output=True, text=True, timeout=60, preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CPU, (2, 2)))
    if r.returncode != 1 or "'g takes 20 stacks and 13 are in use here" not in r.stderr: return f"{n} words before a call that lies too deep: exit {r.returncode} {r.stderr[-300:]!r}"
def small_stack(_):
    nest = "'t [{'leaf int 'node t list} either] type 'wrap [t] [t] effect () 'wrap let 1 'leaf tag 200000 (drop 'v let [v] list 'node tag wrap) for print"
    r = subprocess.run(["sh", "-c", 'ulimit -s 1024; echo "$1" | "$0"; echo "$2" | "$0"', BINS[0], "'terminal platform 1 print", harness.given(nest)], capture_output=True, text=True, timeout=60)
    if not r.stdout.startswith("1\n") or "this is nested too deep" not in r.stderr: return f"a C stack of 1 MB: {r.stdout[:60]!r} {r.stderr[-300:]!r}"
# files of zeros past the limits. read refuses more than 256 MiB, so a program has room for what it read once more, and a
# player streams a WAV whose audio is too long for one list
def huge(_):
    big, wav, much = TMP + "/big", TMP + "/long.wav", TMP + "/much"
    with open(much, "wb") as f: f.truncate(200 << 20)
    # the file is not too large, so what ends the program is that it holds three of them
    r = subprocess.run([BINS[0], much], input="args 0 get (fail) else read (fail) else 'a let args 0 get (fail) else read (fail) else 'b let args 0 get (fail) else read print", capture_output=True, text=True, timeout=60)
    if r.returncode != 1 or not re.search(r"read: \S+/much holds \d+ bytes or more, and its stack has room for no more", r.stderr): return f"three files of 200 MiB: exit {r.returncode} {(r.stdout + r.stderr)[-300:]!r}"
    with open(big, "wb") as f: f.truncate((1 << 28) + 1)
    with open(wav, "wb") as f:
        n = 70 << 20; f.write(b"RIFF" + struct.pack("<I", n + 36) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 8000, 8000, 1, 8) + b"data" + struct.pack("<I", n)); f.truncate(n + 44)
    r = subprocess.run([BINS[0], big], input="args 0 nth 268435450 99 read-at (fail) else len print", capture_output=True, text=True, timeout=60)
    if (r.returncode, r.stdout) != (0, "7\n"): return f"read-at at the end of a large file: {(r.stdout + r.stderr)[-300:]!r}"
    for src, arg, want in (("args 0 get (fail) else read {'ok (drop \"it was read\") 'no (args 0 get (fail) else len skip)} case print", big, ": File too large\n"),
        (harness.source("wav") + "args 0 get (fail) else read (fail) else 'f let f wav-decode {'ok (drop) 'no (print)} case f f f wav-open (fail) else 73400319 wav-seek wav-next (fail) else len print drop", wav, "wav: decodes to 293601280 bytes of audio; wav-decode gives at most 268435456\n4\n")):
        r = subprocess.run([BINS[0], arg], input=src, capture_output=True, text=True, timeout=60)
        if (r.returncode, r.stdout, r.stderr) != (0, want, ""): return f"{os.path.basename(arg)}: wanted {want!r}, got {(r.stdout + r.stderr)[-300:]!r}"
# a SoundFont of one preset and one instrument, each with these zones, and a looped sine. A zone is a list of (operator, amount)
def sf2(preset=[[(41, 0)]], inst=[[(54, 1), (53, 0)]], phdr_size=None, program=0):
    chunk = lambda name, b, size=None: name + struct.pack("<I", len(b) if size is None else size) + b + bytes(len(b) % 2)
    bags = lambda zones: b"".join(struct.pack("<2H", at, 0) for at in itertools.accumulate(map(len, zones), initial=0))
    gens = lambda zones: b"".join(struct.pack("<HH", op, v & 65535) for z in zones for op, v in z) + bytes(4)
    sine = struct.pack("<4000h", *(int(12000 * math.sin(i * math.pi / 50)) for i in range(4000)))
    tables = [(b"phdr", b"P".ljust(20, b"\0") + struct.pack("<H", program) + bytes(16) + b"EOP".ljust(20, b"\0") + struct.pack("<3H", 0, 0, len(preset)) + bytes(12)), (b"pbag", bags(preset)), (b"pmod", bytes(10)), (b"pgen", gens(preset)),
              (b"inst", b"I".ljust(22, b"\0") + b"EOI".ljust(20, b"\0") + struct.pack("<H", len(inst))), (b"ibag", bags(inst)), (b"imod", bytes(10)), (b"igen", gens(inst)),
              (b"shdr", b"S".ljust(20, b"\0") + struct.pack("<5IBbHH", 0, 3900, 1000, 3000, 44100, 60, 0, 0, 1) + bytes(46))]
    lists = chunk(b"LIST", b"sdta" + chunk(b"smpl", sine)) + chunk(b"LIST", b"pdta" + b"".join(chunk(n, b, phdr_size if n == b"phdr" else None) for n, b in tables), None if phdr_size is None else (1 << 31) - 1)
    return b"RIFF" + struct.pack("<I", len(lists) + 4 if phdr_size is None else (1 << 32) - 1) + b"sfbk" + lists
# fonts and songs that once stopped synth.slap, or kept it for minutes. Each is refused, and the first plays
def odd_fonts(_):
    note, silent = "0 144 0 60 100 cue 240 128 0 60 0 cue", "renders only silence"
    bend = "0 176 0 101 0 cue 0 176 0 100 0 cue 0 176 0 6 127 cue 0 176 0 100 2 cue 0 176 0 6 127 cue 0 224 0 16383 0 cue 0 144 0 127 100 cue 240 128 0 127 0 cue"
    zone = [(54, 1), (53, 0)]
    for i, (font, song, want) in enumerate(((sf2(), note, "played"), (sf2(phdr_size=0x70000000), note, "lacks a table"), (sf2(), bend, silent), (sf2(inst=[[(54, 1), (58, 0), (56, 32767), (53, 0)]]), note, silent),
            (sf2([[(41, 0)]] * 40, [zone] * 40), note, "more than 1024 voices"), (sf2([[(41, 0)]] * 1000, [zone] * 1000), note, "more than 262144 settings"), (sf2([[(41, 0)]] * 1000, [zone] * 1000, program=5), "0 192 0 5 0 cue " + note, "more than 262144 settings"))):
        path = f"{TMP}/odd-font-{i}"
        with open(path, "wb") as f: f.write(font)
        code = "(=b =a =channel =status =tick {'tick tick 'status status 'channel channel 'a a 'b b}) =cue {'division 480 'events [0 176 0 91 0 cue " + song + "] list} args 1 take render-midi {'ok (drop \"played\") 'no ()} case print"
        r = subprocess.run([BINS[0], path], input=harness.source("synth") + code, capture_output=True, text=True, timeout=20)
        if r.returncode or want not in r.stdout: return f"odd font {i}: wanted {want!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-300:]!r}"
    # macOS shares the place in a file between all who open its descriptor
    with open(f"{TMP}/digits", "w") as f: f.write("0123456789")
    with open(f"{TMP}/digits") as f: r = subprocess.run([BINS[0]], input='"/dev/fd/%d" 0 4 read-at (fail) else print "/dev/fd/%d" 0 4 read-at (fail) else print' % (f.fileno(), f.fileno()), pass_fds=[f.fileno()], capture_output=True, text=True, timeout=20)
    if r.stdout != "0123\n0123\n": return f"read-at of a descriptor, twice from place 0: {(r.stdout + r.stderr)[-300:]!r}"
def closed(_):
    for code, want in (("1 print", "-- line 1: /dev/stdout: Bad file descriptor\n"), ("\"/dev/stdout\" \"x\" write {'ok (drop \"said ok\") 'no ()} case \"/dev/stderr\" swap write (fail) else drop", "/dev/stdout: Bad file descriptor"), ("0 (dup 9999 lt) (dup print 1 add) while \"went on\" fail", "-- line 1: /dev/stdout: "),
        ("\"/dev/stdout\" \"x\" write {'ok (drop) 'no (drop)} case \"nofile\" read {'ok (drop) 'no (drop)} case 1 print", "-- line 1: /dev/stdout: Bad file descriptor\n"),
        ("1 print \"/dev/stderr\" \"\" write (fail) else drop \"nofile\" read {'ok (drop) 'no (drop)} case 2 print", "-- line 1: /dev/stdout: Bad file descriptor\n")):
        r = subprocess.run(["sh", "-c", '"$0" >&-', BINS[0]], input=harness.given(code), capture_output=True, text=True, timeout=60)
        if r.returncode != 1 or r.stderr != want + "cannot write to stdout: Bad file descriptor\n" and not (want[:2] == "--" and r.stderr.startswith(want)): return f"{code} with stdout closed: exit {r.returncode}, {r.stderr!r}"
# the words for the system around a program, and a program from a file, which has stdin for itself
def system(b):
    d = tempfile.mkdtemp(dir=TMP); here = os.path.join(d, "here.slap"); bad = []
    def go(code, *args, **k):
        with open(here, "w") as f: f.write(harness.given(code))
        r = subprocess.run([b, "--run", here, *args], capture_output=True, text=True, timeout=60, **k); return r.returncode, r.stdout, said(r.stderr)
    for code, args, k, want in (
        ("#!/usr/bin/env -S slap --run\nargs print true () (read-line {'ok (print true) 'no (drop false)} case) while", ["--x", "y"], {"input": "a\n\nb"}, (0, '["--x" "y"]\na\n\nb\n', "")),
        ('1 print 7 exit 2 print', [], {}, (7, "1\n", "")), ("1 2 lt (0 exit) (3) if print", [], {}, (0, "", "")), ("-1 exit", [], {}, (1, "", "-- line 1: exit: expected a code from 0 to 255, got -1\n")),
        ('"SLAP_TEST" env-var print "SLAP_NONE" env-var print "A=B" env-var print "" env-var print', [], {"env": {"SLAP_TEST": "é=1", "A": "1", "PATH": os.environ["PATH"]}}, (0, "[195 169 61 49] 'ok\n{} 'no\n{} 'no\n{} 'no\n", "")),
        ('["sh" "-c" "cat; echo e >&2; exit 3"] list "in" 20000 command (=r [r .out r .err r .code int-str] "" join) map-ok say', [], {"input": "not this"}, (0, "ine\n3\n", "")),
        ('["sh" "-c" "kill -9 $$"] list "" 20000 command (.code) map-ok print', [], {}, (0, "137\n", "")), ('["echo" "a b;" "$HOME"] list "" 20000 command (.out) map-ok say', [], {}, (0, "a b; $HOME\n\n", "")),
        ('["no-such-one"] list "" 20000 command print', [], {}, (0, "\"no-such-one: No such file or directory\" 'no\n", "")), ('["sleep" "9"] list "" 50 command print', [], {}, (0, "\"sleep: timed out after 50 ms\" 'no\n", "")),
        ('[] list (int-str) map "" 1 command print', [], {}, (1, "", "-- line 1: command: expected a program and its words, got an empty list\n")), ('"x" 1 sleep drop -1 sleep', [], {}, (1, "", "-- line 1: sleep: expected 0 to 86400000 ms, which is a day, got -1\n")),
        ('''args 0 nth =D (D swap cat) =under "/a/b" under make-dir print "/a/b" under make-dir print "/a/b/f" under "xyz" write print "/a/b/f" under file-info (=i i .size int-str i .dir show cat) map-ok print "/a" under file-info (.dir show) map-ok print
"/a/b/f/g" under make-dir {'no (drop "no") 'ok (drop "ok")} case print "/a" under delete {'no (drop "no") 'ok (drop "ok")} case print "/a/b/f" under delete print "/a/b" under delete print "/a" under delete print "/a" under =a a file-info {'no (a is-missing) 'ok (drop false)} case print''', [d], {}, (0, "{} 'ok\n" * 3 + "3false\ntrue\nno\nno\n" + "{} 'ok\n" * 3 + "true\n", ""))):
        got = go(code.replace("map-ok", "(fail) else") if False else re.sub(r"(\((?:=\w )?[^()]*(?:\([^()]*\)[^()]*)*\)) map-ok", r"(\1 apply ok) then (fail) else", code), *args, **k)
        if got != want: bad.append(f"{code}: wanted {want!r}, got {got!r}")
    # its text reaches a command when the program has no stdin of its own
    with open(here, "w") as f: f.write(harness.given('["cat"] list "my input" 20000 command (fail) else .out print'))
    if (r := subprocess.run(["sh", "-c", 'exec "$0" --run "$1" <&-', os.path.abspath(b), here], capture_output=True, text=True, timeout=60)).stdout != "my input\n": bad.append(f"a command without a stdin: {r}")
    # a command gets none of the program's files and sockets
    got = go('[47123 47124 47125] list 0 swap (=p =held p listen {\'ok (["sh" "-c" "for i in 3 4 5 6 7 8 9; do [ -e /dev/fd/$i ] && echo $i; done; echo done"] list "" 20000 command (fail) else .out out close) \'no (drop "done" print)} case held) each drop', close_fds=True)
    if got != (0, "done\n" * 3, ""): bad.append(f"a command got the program's files: {got!r}")
    for args, code, want in (([], "read-line print", "-- line 1: read-line: the program itself came on stdin, so nothing else can. Run it as slap --run file.slap\n"), (["--run", d + "/none"], "", f"--run: {d}/none: No such file or directory\n")):
        r = subprocess.run([b, *args], input=code, capture_output=True, text=True, timeout=60)
        if (r.returncode, said(r.stderr)) != (1, want): bad.append(f"{args} {code}: {r.stderr!r}")
    return "\n".join(bad) or None
# which words a file has: those of the platforms that it asks for itself, and the names of the others are free
def platform_rules(_):
    bad = []
    for args, code, want in (([], "1 print", "-- line 1: 'print' is not defined here. It is a word of 'terminal: say 'terminal platform first\n"), ([], "\"x\" read", "-- line 1: 'read' is not defined here. It is a word of 'files: say 'files platform first\n"),
        ([], "'terminal platform 'terminal platform 3 =read 4 =event read event add print", "7\n"), ([], "3 =print 'terminal platform", "-- line 1: 'print' is defined twice for this file: by 'terminal platform, and in line 1. Names are never rebound, so one of them needs another\n"),
        ([], "'terminal platform (1) =out", "-- line 1: 'out' is already defined by 'terminal platform. Names are never rebound; pick another\n"), ([], "'disk platform", "-- line 1: there is no platform 'disk. They are 'terminal, 'files, 'process, 'clock, 'net, 'window, 'entropy\n"),
        ([], "('files platform)", "-- line 1: platform stands outside of all brackets\n"), ([], "\"files\" platform", "-- line 1: platform needs a written name right before it, as in: 'terminal platform\n"), ([], "1 =platform", "-- line 1: 'platform' is already defined by the language. Names are never rebound; pick another\n"),
        ([], "'window platform", "-- line 1: 'window needs a window, and this is the terminal build. Build it with -DSLAP_SDL, or pass --headless to run without one\n"), (["--headless"], "'window platform 'terminal platform event print 0 clear", "{'h 480 'w 640} 'resize 'ok\n"),
        (["--show", "--check"], "'terminal platform \"./examples/lib/uuid.slap\" import", "stacks: 0\nimports examples/lib/uuid.slap\nimports examples/lib/reader.slap\n'terminal is given to the program\n'entropy is given to examples/lib/uuid.slap\n")):
        r = subprocess.run([BINS[0], *args], input=code, bare=True, capture_output=True, text=True, timeout=60); got = r.stdout or said(r.stderr)
        if got != want: bad.append(f"{code}: wanted {want!r}, got {got!r}")
    # what a file imports was asked for by another one, so it gives this one none of it
    with open(f"{TMP}/asks.slap", "w") as f: f.write("'terminal platform (print) =shown")
    for code, want in (('"./asks.slap" import 1 shown', "1\n"), ('"./asks.slap" import 1 shown 2 print', "-- line 1: 'print' is not defined here. It is a word of 'terminal: say 'terminal platform first\n")):
        r = subprocess.run([BINS[0]], input=code, bare=True, capture_output=True, text=True, timeout=60, cwd=TMP); got = r.stdout or said(r.stderr)
        if got != want: bad.append(f"{code}: wanted {want!r}, got {got!r}")
    # each file here asks for what it uses, and for no more
    for path in glob.glob("examples/**/*.slap", recursive=True) + glob.glob("tests/*.slap"):
        with open(path) as f: text = f.read()
        asks = re.findall(r"'([a-z]+) platform", re.sub(r'"(?:\\.|[^"\\])*"|--[^\n]*', " ", text))
        if set(asks) != set(harness.platforms_of(text)): bad.append(f"{path} asks for {sorted(asks)} and uses {sorted(harness.platforms_of(text))}")
    return "\n".join(bad) or None
def options(_):
    def go(*args, code): r = subprocess.run([BINS[0], *args], input=code, capture_output=True, text=True, timeout=60); return r.returncode, r.stdout, said(r.stderr)
    for o in (["--show", "--headless"], ["--headless", "--show"]):
        if (got := go(*o, code="(add) =g (=x x .a not) =h (drop) =k"))[1].split("\n")[:3] != ["[number number] [number] (...) effect 'g let", "[{'a bool 'a}] [bool] (...) effect 'h let", "['a] [] (...) effect 'k let"]: return f"{o}: {got}"
        if "\n1\nstack 0 held at most" not in (got := go(*o, "a", code="args count print drop"))[1]: return f"{o}: {got}"
    # make slap-wasm embeds the files that --show names
    # a text made for each chunk stays until the walk ends, so a WAV of many fmt chunks once filled a stack. This one has 480,000 bytes, and nothing else may pile up
    many = """"./examples/lib/wav.slap" import
pile ("RIFF0000WAVE" append 20000 (drop "fmt " append [16 0 0 0 1 0 2 0 68 172 0 0 16 177 2 0 4 0 16 0] (itob push) each) for "data" append [4 0 0 0 1 2 3 4] (itob push) each) build
wav-open (fail) else .frames print"""
    got = go("--show", code=many); held = re.search(r"stack 0 held at most (\d+) bytes", got[1])
    if got[0] or "\n1\n" not in "\n" + got[1] or not held or int(held[1]) > 600000: return f"a WAV of 20000 fmt chunks: {got}"
    if (got := go("--show", "--check", code='"./examples/lib/json.slap" import "a" -- "./no.slap" import\ndrop')) != (0, "stacks: 0\nimports examples/lib/json.slap\nimports examples/lib/reader.slap\nimports examples/lib/nodes.slap\n", "type check passed\n"): return f"--show --check: {got}"
    # a word that stops the program has no effect to paste
    if (got := go("--show", code='("bye" fail) =usage (1) =one (apply) =h (=f pile (f apply) build) =made'))[1].split("\n")[:4] != ["'usage never comes back, so it has no effect", "[] [int] (...) effect 'one let", "['a (['a] ['b])] ['b] (...) effect 'h let", "['a (['a 'b pile] ['c 'b pile])] ['c 'b list] (...) effect 'made let"]: return f"--show: {got}"
    for args, code, want in ((["--check"], '"ran" print event drop', (0, "", "type check passed\n")), (["--check"], '"a" 1 add drop', (1, "", "-- line 1: add: expected int, got str\n")), (["a", "--check"], "args print", (0, '["a" "--check"]\n', "")),
        (["--headless"], "event drop -1 -1 1 1 4 rect", (1, "", "-- line 1: rect: colour 4 is not 0 to 3\n")), (["--headless"], "event drop 0 0 1 1 -1 rect", (1, "", "-- line 1: rect: colour -1 is not 0 to 3\n")),
        # it is clipped before it draws, or this takes minutes
        (["--headless"], "event drop -9223372036854775807 0 9223372036854775807 1000000000 3 rect 0 0 1000000000 1000000000 3 rect 1 print", (0, "1\n", "")),
        (["--headless"], "0 0 1 1 1 1 rect", (1, "", "-- line 1: rect: there is no canvas yet. The first event makes it\n")),
        (["--headless"], '7999 "abcd" play', (1, "", "-- line 1: play: expected a rate of 8000 to 384000 Hz, got 7999\n")), (["--headless"], '8000 "abc" play', (1, "", "-- line 1: play: expected whole frames of 4 bytes, a 16-bit left and then right sample, got 3 bytes\n")),
        ([], " " * (2 ** 24 + 1), (1, "", "-- the program is longer than 16 MiB. Data comes from read, not from the program's text\n")), ([], " " * (2 ** 24 - 6) + "1 drop", (0, "", "")),
        (["--chekc"], "1 print", (1, "", "unknown flag: --chekc\nusage: slap [--check] [--headless] [--profile] [--show] [args...] < file.slap\n       slap [--check] [--headless] [--profile] [--show] --run file.slap [args...]\n"))):
        if (got := go(*args, code=code)) != want: return f"{args} {code}: wanted {want}, got {got}"
    # a block copy to new memory takes no time beside a loop, and a timer's signals gave it a fifth
    code, _, err = go("--profile", code="0 64 range =xs (30000 (dup 0 gt) (dec) while drop) =spin {'a pile 'b 1} (400 (drop spin (xs append) 'a edit spin) for) build drop")
    spent = [(l.rpartition(" ")[0], int(l.rpartition(" ")[2])) for l in err.splitlines()]; whole = sum(n for _, n in spent)
    if code or whole < 50_000_000 or sum(n for p, n in spent if "append" in p) * 20 > whole or sum(n for p, n in spent if "spin" in p) * 2 < whole: return f"--profile of a loop and a copy: exit {code} {err[-500:]}"
    # the ticks of the profile's clock come seldom on a busy machine, so each path that is asked for takes some 80 ms.
    # call paths: a word called by its own frame and one written out in place, a recursion that folds, a chain of ifs as one, and a name that copies
    code, _, err = go("--profile", code="'fib [int] [int] effect ('n let {(n 0 eq) (0) (n 1 eq) (1) (n 1 sub fib n 2 sub fib add)} if) 'fib let (35 fib drop) 'f let [1 2 3 4 5 6 7 8] 'v let [v v v v v v v v] 'u let [u u u u u u u u] 'w let 'look [int] [int] (dup 0 lt (look) () if w drop 1 add) effect def 0 (dup 2000000 lt) (look) while drop f 1 0 div")
    lines = [l for l in err.splitlines() if l != "-- line 1: div: 1 by 0"]; paths = {l.rsplit(" ", 1)[0] for l in lines}
    if code != 1 or len(lines) == len(err.splitlines()) or not {"f;fib", "f;fib;if;add", "while;look;w"} <= paths or any(bad in p for p in paths for bad in ("fib;fib", "if;if", "w;")) or not all(re.fullmatch(r"\S+ [1-9]\d*", l) for l in lines): return f"--profile: exit {code} {err}"
# The shell, a line at a time from a terminal: what it shows after each, as a text or, when it fails, a pattern. A failed line leaves everything as it was
BY_LINE = [("1 2 add", "3"), ("dup", "3 3"), ("add 'x let", "(empty)"), ("x 1 add", "7"), ('"a" add', "-- line 5: add: expected number, got str.\n   it is neither an int nor a float, nor slots of them\n7"), ("5 'y let 0 div", "-- line 6: div: 7 by 0\n7"), ("y", "-- line 7: 'y' is not defined.*\n7"),
    ("(1 add) 'more let more", "8"), ("more (0 div) 'bad let bad", "-- line 9: div: 9 by 0\n8"), ("bad", "-- line 10: 'bad' is not defined.*\n8"), ("drop 'net platform 0 listen (fail) else", "socket"), ("close 1 0 div", "-- line 12: div: 1 by 0\nsocket"), ("close", "(empty)"),
    # a list, a name and an open pile go on to later lines, and a word with a frame of its own runs from any
    ("[1 2 3] list 'xs let pile 4 push", "[4]"), ("xs append () build", "[4 1 2 3]"), ("'sq [int] [int] effect (dup mul) 'sq let (sq) map", "[16 1 4 9]"), ("drop xs (sq) map 'ys let xs ys", "[1 2 3] [1 4 9]"), ("drop drop 7 (1 add)", "7 (...)"), ("apply 'k let 'g [int] [int] effect (k add) 'g let 2 g", "10"),
    # what a line leaves is settled there: this tag has no other alternative
    ("drop none", "{} 'no"), ("1 'ok tag", "{} 'no 1 'ok"), ("(fail) else", "-- line 22: else: it takes .*\n   only one of them has 'no\n{} 'no 1 'ok"), ("drop drop 'window platform", "-- line 23: 'window needs a window, and the shell has none.*\n{} 'no 1 'ok"), ("(1 2", "-- line 24: the text ends before the closing \\) of this\n{} 'no 1 'ok"),
    ('drop drop \'terminal platform 1 print "a" 2', '1\n"a" 2'), ("'t [{'leaf int 'node t list} either] type 'id2 [t] [t] effect () 'id2 let drop drop 1 'leaf tag id2", "1 'leaf"), ("200000 (drop 'v let [v] list 'node tag id2) for", "\\[+-- line 27: this is nested too deep.*\n1 'leaf"), ("drop", "(empty)"),
    # the line after an import is the shell's own
    ('"./examples/lib/strings.slap" import', "(empty)"), ("zork", "-- line 30: 'zork' is not defined.*\n\\(empty\\)"), ("(1) 'only let 2 'only let", "-- line 31: 'only' is already defined\\. Names.*\n\\(empty\\)"), ("1 drop", "(empty)"),
    # a body keeps a name of the line that it comes from, a word with an effect leaves an open pile to its line, and a ref that it gives only loads on any line
    ("4 (=kept-4 (kept-4 add)) apply =plus-4", "(empty)"), ("1 plus-4 apply", "5"), ("drop pile 5 push", "[5]"), ("3 sq", "[5] 9"), ("drop () build", "[5]"), ("drop 'one-ref [] [int ref] effect ([1] list 0 ref (fail) else swap drop) =one-ref one-ref =q-ref", "(empty)"), ("9 q-ref store", "-- line 39: store: .*\n.*a finished list never changes.*\n\\(empty\\)"), ("q-ref load", "1"),
    # two words that call each other, and a word that stores through its own ref, which no line has called yet
    ("drop 'odd? [int] [bool] effect", "(empty)"), ("'even? [int] [bool] (=n n 0 eq (true) (n 1 sub odd?) if) effect def", "(empty)"), ("'odd? (=n n 0 eq (false) (n 1 sub even?) if) def", "(empty)"), ("10 even?", "true"), ("drop (5 push-ref =r 6 r store) =put-six pile (1 push put-six) build", "[1 6]")]
# each step waits for a text and sends another, or None for ^C, which reaches every process of the shell
def talk(b, steps, *args):
    up, down = pty.openpty(); p = subprocess.Popen(["sh", "-c", 'ulimit -n 32; exec "$0" "$@"', b, *args], stdin=down, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True); os.close(down)
    got, timer = b"", threading.Timer(60, os.killpg, (p.pid, signal.SIGKILL)); timer.start()
    for wait, send in steps:
        while not got.endswith(wait) and (c := os.read(p.stdout.fileno(), 65536)): got += c
        if send is None: time.sleep(.05); os.killpg(p.pid, signal.SIGINT)
        else: os.write(up, send)
        got += b"~"
    got += p.stdout.read(); code = p.wait(); timer.cancel(); os.close(up); return code, said(got.decode())
def by_line(b):
    code, got = talk(b, [(b"> ", (l + "\n").encode()) for l, _ in BY_LINE] + [(b"> ", b"\4")]); shown = [x.removesuffix("\n") for x in "".join(got).replace("> ~\n", "> ~").split("> ~")[1:]]
    for (line, want), s in zip(BY_LINE, shown):
        if not (re.fullmatch(want, s) if "-- " in want else want == s): return f"shell: {line}\n  wanted {want!r}, got {s[-300:]!r}"
    if (code, len(shown)) != (0, len(BY_LINE) + 1): return f"shell: exit {code} after {len(shown)} prompts: {got[-300:]!r}"
    # more failed lines than there are descriptors, and the exit code is the last line's
    code, got = talk(b, [(b"> ", l) for l in [b"0\n"] + [b"1 add\n", b"0 div\n"] * 20 + [b"\4"]])
    if code != 1 or not got.endswith("div: 20 by 0\n20\n> ~\n"): return f"shell: exit {code}, {got[-200:]!r}"
    # ^C ends the line that runs, and not the shell
    code, got = talk(b, [(b"> ", b"7\n"), (b"7\n> ", b'\'terminal platform "in it\\n" out 7 (true) () while\n'), (b"in it\n", None), (b"-- stopped\n7\n> ", b"1 add\n"), (b"8\n> ", None), (b"\n> ", b"1 add\n"), (b"9\n> ", b"\4")])
    if code != 0: return f"shell: ^C: exit {code}, {got!r}"
    code, got = talk(b, [], "--profile")
    if code != 1 or "--profile expects a program on stdin" not in got: return f"shell --profile: exit {code}, {got!r}"
# the decoders against the pcm that harness.py holds
def decodes(_):
    for f, want in harness.PCM.items():
        lib = f.rsplit(".", 1)[1]
        r = subprocess.run([BINS[0], f], input=harness.source(f"{lib}-run").encode(), capture_output=True, timeout=60)
        if (len(r.stdout), hashlib.sha256(r.stdout).hexdigest()) != want: return f"{lib}.slap on {f}: {len(r.stdout)} bytes that are not the expected {want[0]} {r.stderr[-300:]!r}"
# a long list of records or of computed values compiles in time in line with its length, though each lies on the stack above the others
def table(_):
    for row in ("{'a 1 'b 2} ", "1 inc ", "[1 2] list ", "\"a\" \"b\" cat ", "pile (1 push) build ", "{'a none 'b [1 2] list} ",
                "1 (dup 5 lt) (inc) while ", "{(1 0 eq) (none) (3 'ok tag)} if "):
        r = subprocess.run([BINS[0]], input="[" + row * 40000 + "] list count print drop", capture_output=True, text=True, timeout=60, preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CPU, (5, 5)))
        if (r.returncode, r.stdout) != (0, "40000\n"): return f"a list of 40,000 times {row}: {r.stderr[-300:]!r}"
# an app that can't use its state file, or what the file names, says why and leaves it alone
def cbor(x):
    if isinstance(x, dict): return bytes([0xa0 + len(x)]) + b"".join(cbor(k) + cbor(v) for k, v in x.items())
    if isinstance(x, list): return bytes([0x80 + len(x)]) + b"".join(map(cbor, x))
    major, n, rest = (3, len(x.encode()), x.encode()) if isinstance(x, str) else (0, x, b"") if x >= 0 else (1, -1 - x, b"")
    return (bytes([major << 5 | n]) if n < 24 else bytes([major << 5 | 24, n]) if n < 256 else bytes([major << 5 | 25]) + n.to_bytes(2, "big")) + rest
def day(y, m, d, text): return {"y": y, "m": m, "d": d, "text": text}
def books(*places): return {"last": places[-1][0] if places else "", "books": [{"path": p, "p": q, "w": w} for p, q, w in places]}
STATES = [
("cal", None, [], "cal: usage: EVENTS.cbor"), ("cal", None, ["no/s.cbor"], "cal: no/s.cbor: No such file or directory"), ("cal", None, ["dir"], "cal: dir: Is a directory"), ("cal", "hidden", ["s.cbor"], "cal: s.cbor: Permission denied"),
("cal", {"events": [day(2026, 2, 28, ""), day(2026, 2, 29, "")]}, ["s.cbor"], "cal: s.cbor: $.events[1]: expected a day in the years 1900 to 9999, got 2026-2-29. Fix or delete it."),
("midi", None, [], "midi: usage: STATE.cbor [FILE.mid [FONT.sf2]]"), ("midi", None, ["s.cbor", "a.mid", "b.sf2", "c"], "midi: usage: STATE.cbor [FILE.mid [FONT.sf2]]"), ("midi", None, ["s.cbor"], "midi: no file named, and s.cbor names none opened before."),
("midi", None, ["no/s.cbor", "a.mid"], "midi: no/s.cbor: No such file or directory"), ("midi", {"mid": "a.mid"}, ["s.cbor"], 'midi: s.cbor: $: missing field "font". Fix or delete it.'),
*(("feed", None, args, "feed: usage: STATE.cbor HOST PATH [HOST PATH ...]") for args in ([], ["s.cbor"], ["s.cbor", "a.com"], ["s.cbor", "a.com", "/", "b.org"])), ("feed", {"seen": []}, ["s.cbor", "a.com", "/"], 'feed: s.cbor: $: missing field "read". Fix or delete it.'),
("feed", None, ["no/s.cbor", "a.com", "/"], "feed: no/s.cbor: No such file or directory"), ("feed", None, ["s.cbor", "a.com", "/a\nb"], "feed: a.com/a\nb: https-get: the host or the path has a space or a control byte"),
("audio", None, [], "audio: usage: STATE.cbor [DIR]"), ("audio", None, ["s.cbor", "songs", "songs"], "audio: usage: STATE.cbor [DIR]"), ("audio", None, ["s.cbor"], "audio: no directory named, and s.cbor names none played before."), ("audio", None, ["no/s.cbor", "songs"], "audio: no/s.cbor: No such file or directory"),
("audio", None, ["s.cbor", "gone"], "audio: gone: No such file or directory"), ("audio", None, ["s.cbor", "dir"], "audio: dir holds no .mp3, .flac or .wav file"), ("audio", {"dir": "songs"}, ["s.cbor"], 'audio: s.cbor: $: missing field "track". Fix or delete it.'),
("audio", {"dir": "songs", "track": "z.wav", "ms": 0}, ["s.cbor"], "audio: s.cbor places z.wav, which songs no longer holds. Delete s.cbor to start from the first track."),
("audio", {"dir": "songs", "track": "a.flac", "ms": -1}, ["s.cbor", "songs"], "audio: s.cbor places a.flac at -1 ms, but a place counts from 0. Fix or delete the state file."),
("book", None, [], "book: usage: STATE.cbor [BOOK.txt]"), ("book", None, ["s.cbor", "book.txt", "book.txt"], "book: usage: STATE.cbor [BOOK.txt]"), ("book", None, ["no/s.cbor", "book.txt"], "book: no/s.cbor: No such file or directory"),
("book", books(), ["s.cbor"], "book: no book named, and s.cbor names none read before."), ("book", books(), ["s.cbor", "gone.txt"], "book: gone.txt: No such file or directory"),
("book", books(("gone.txt", 0, 0)), ["s.cbor"], "book: s.cbor names gone.txt as read last, relative to the directory it ran in: gone.txt: No such file or directory"),
("book", books(("x", 0, 1), ("y", 0, 0), ("x", 1, 1)), ["s.cbor", "book.txt"], "book: s.cbor has two entries for x. Delete one."),
*(("book", books(("book.txt", p, w)), ["s.cbor"], f"book: s.cbor places book.txt at paragraph {p}, word {w}, {why}") for p, w, why in ((-1, 0, "but a place counts from 0."), (0, -1, "but a place counts from 0."), (13, 0, "past its end, so the book changed."), (0, 4, "past its end, so the book changed."), (1, 1, "past its end, so the book changed."))),
]
def stated(c):
    app, state, args, want = c
    d = tempfile.mkdtemp(dir=TMP); os.mkdir(d + "/dir")
    for f in ("fonts", "book.txt", "songs"): os.symlink(f"{TMP}/{f}", f"{d}/{f}")
    raw = cbor(state) if state else b""  # an app may write a hidden file, but not read it
    if state:
        with open(d + "/s.cbor", "wb") as f: f.write(raw)
        if state == "hidden": os.chmod(d + "/s.cbor", 0o200)
    loop = "(session 'again of) () while" if app == "audio" else "(react) events"
    text = harness.source(app + "-app"); assert text.count(loop) == 1
    r = subprocess.run([BINS[0], "--headless", *args], input=text.replace(loop, '"it started" fail'), cwd=d, capture_output=True, text=True, timeout=10)
    if state: os.chmod(d + "/s.cbor", 0o600)
    if r.returncode != 1 or want not in said(r.stderr) or state and open(d + "/s.cbor", "rb").read() != raw: return f"{app} {args}: wanted {want!r}, got exit {r.returncode} {r.stderr[:400]!r}"
# (app, arguments, the file at the start, what another window writes on the third tick, the events, the file at the end): a save keeps what the other window did
TWO = [("cal", [], {"events": [day(2026, 10, 24, "a"), day(2026, 10, 24, "b")]}, {"events": [day(2026, 10, 24, "a"), day(2026, 10, 24, "b"), day(2026, 1, 2, "theirs")]}, [(4, "keydown", 13), (5, "text", "mine"), (5, "keydown", 13), (6, "keydown", 108), (7, "keydown", 120)],
        {"events": [day(2026, 10, 24, "a"), day(2026, 1, 2, "theirs"), day(2026, 10, 23, "mine")]}),
    # an event that the other window dropped does not come back, and dropping it here too drops no other
    ("cal", [], {"events": [day(2026, 10, 23, "a"), day(2026, 10, 23, "b")]}, {"events": [day(2026, 10, 23, "a")]}, [(4, "keydown", 120)], {"events": [day(2026, 10, 23, "a")]}),
    ("book", ["book.txt"], books(("x", 1, 2), ("book.txt", 3, 2)), books(("book.txt", 3, 2), ("y", 5, 6), ("x", 7, 8)), [(4, "keydown", 103)], books(("y", 5, 6), ("x", 7, 8), ("book.txt", 0, 0))),
    ("feed", ["a.com", "sample.xml"], {"read": ["old"]}, {"read": ["old", "theirs"]}, [(4, "keydown", 13)], {"read": ["old", "theirs", "http://example.com/slap/peek"]})]
def two(c):
    app, args, start, other, script, want = c
    d = tempfile.mkdtemp(dir=TMP); path = d + "/two.cbor"
    for f in ("fonts", "book.txt", "sample.xml"): os.symlink(f"{TMP}/{f}", f"{d}/{f}")
    with open(path, "wb") as f: f.write(cbor(start))
    with open(d + "/other", "wb") as f: f.write(cbor(other))
    text = harness.source(app + "-app")
    text = re.sub(r"\bdatetime\b", "2026 9 23 calendar", text).replace("host path https-get", "{'status 200 'headers [] list 'body path read (fail) else 'whole true} 'ok tag"); assert text.count("'tick (drop ") == 1
    text = text.replace("'tick (drop ", "'tick (3 eq (\"two.cbor\" \"other\" read (fail) else write (fail) else drop) when ")
    r = subprocess.run([BINS[1], "--headless", "two.cbor", *args], input=text, cwd=d, env=dict(os.environ, SHOTS="9", EVENTS="".join(" ".join(map(str, e)) + "\n" for e in script) + "\n"), capture_output=True, text=True, timeout=60)
    got = open(path, "rb").read()
    if r.returncode or r.stderr or got != cbor(want): return f"two windows on {app}: exit {r.returncode} {r.stderr[-300:]}\n  wanted {cbor(want)}\n     got {got}"
# each section of scale.slap is a program, after the words of the first section
_, TIMES, *SCALE = open("tests/scale.slap").read().split("\n\n")
def scale(section):
    text = harness.flat(TIMES + "\n" + section, "tests", set())
    r = subprocess.run([BINS[0]], input=text, capture_output=True, text=True, timeout=20)
    if r.returncode or r.stderr or r.stdout: return f"scale.slap, {section[3:section.index(chr(10))]}: {(r.stdout[-300:] + r.stderr[-300:])!r}"
# lil.slap: a program of the whole language, whose output lilt wrote, and a host that gives an interface, a function and a file, runs the
# program 20 instructions at a time, calls a function of Lil, and gets what is wrong with a text. tests/decker-refs.py compares the two at length
LIL_HOST = r'''"./examples/lib/lil.slap" import
[lil-vm want] [lil-vm val]
({'get (=g "get " g .name cat " " cat g .id int-str cat " " cat g .key l-str cat "\n" cat out g .key l-str "add" eq ({'id 0 'self g .id} #nat) (512 l-whole) if)
 'set (=g "set " g .name cat "." cat g .key l-str cat ":" cat g .is l-str cat "\n" cat out g .is)
 'call (=c {(c .id 1 eq) (lil-halt NIL) (c .id 2 eq) ("new" 9 l-whole lil-let NIL) (c .args 0 get (drop NIL) else l-float c .self itof add l-num)} if)
 'import (=p p l-str "m" eq ("x:5 on g do x end" #str) (NIL) if)
 'encode (=f "%%card" f .id int-str cat #str) 'decode (=t {'name "card" 'id t len} #iface)} case) effect =host
lil-machine (
 "card" {'name "card" 'id 7} #iface lil-let
 "d.c:card d.c.size:3 (list card.size,card.add[1],d.c.size),(list \"%J\" format card),(list (\"%J\" parse \"%%card999\").size),(list import[\"m\"]),(list import[\"n\"]),list typeof card" lil-load (drop "no" fail) else =block
 block lil-start (20 (host) lil-run not) () while lil-result l-shown "\n" cat out
 "on f a b do a+b end" lil-load (drop "no" fail) else lil-start 1000 (host) lil-run drop lil-result =f f [2 l-whole 3 l-whole] list lil-call 1000 (host) lil-run drop lil-result l-shown "\n" cat out
 -- a program that is stopped in a function leaves nothing of it behind, a variable that a function of the host makes is there afterwards, and a number keeps its digits where C's do not
 "stop" {'id 1 'self 0} #nat lil-let "def" {'id 2 'self 0} #nat lil-let
 ["x:1 on f y do local z:7 on g do stop[] end x:2 g[] x:3 end f[5]" "x,(list z),list y" "on f do local w:1 def[] new end f[]" "on h v do v,new end h[x]" "8999999999999997"] list
 (lil-load (drop "no" fail) else lil-start (20 (host) lil-run not) () while lil-result l-shown "\n" cat out) each
 (count) 'outer ask print 'env of print
 "1+" lil-load {'ok (drop) 'no (=w w print)} case
) build drop
'''
LIL_HOSTED = """set card.size:3
get card 7 size
get card 7 add
get card 7 size
get card 9 size
((512,8,512),"%%card7",512,{"x":5,"g":on g do ... end},nil,"card")
5

(2,nil,nil)
9
(2,9)
8999999999999997
0
0
{'column 2 'row 0 'why "Expected name, but found the end of the script."}
"""
def lil(_):
    with open("tests/lil/all.out", "rb") as f: want = f.read()
    with open("examples/lil-run.slap") as f: r = subprocess.run([BINS[0], "tests/lil/all.lil"], stdin=f, capture_output=True, timeout=60)
    got = r.stdout.split(b"\n"); at = next((i for i, line in enumerate(want.split(b"\n")) if got[i:i + 1] != [line]), -1)
    if r.returncode or r.stdout != want: return f"lil: line {at + 1} of all.out: wanted {want.split(bytes([10]))[at]!r}, got {got[at:at + 1]}, exit {r.returncode} {r.stderr[-300:]!r}"
    r = subprocess.run([BINS[0]], input=LIL_HOST, capture_output=True, text=True, timeout=60)
    if (r.returncode, r.stdout, r.stderr) != (0, LIL_HOSTED, ""): return f"lil's host: wanted {LIL_HOSTED!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-600:]!r}"
# deck.slap: two decks, and what lilt writes of them. whole.deck has each kind of widget, an image of each form, a font, a sound, patterns, a module and a contraption,
# and broken.deck what Decker repairs. Then an empty text, a deck that wants more memory than deck.slap gives, a picture whose codes lead back to themselves, and fields that are read and changed in place
DECK = r""""./examples/lib/deck.slap" import
deck-new (
 args (=path path ".deck" cat read (fail) else deck-read (fail) else drop deck-write =text text path ".out" cat read (fail) else eq (path " as Decker writes it" cat print) (text out) if) each
 "tests/lil/whole.deck" read (fail) else deck-read (fail) else drop
 (count) 'widgets ask print (1 peek (fail) else .name) 'cards ask print
 (0 peek (fail) else .widgets .from) 'cards ask =first first dk-widget-at =go [go .pos .x go .size .x] print go .kind {'button (.shortcut) '_ ("")} case print
 go {'x 70 'y 8} 'pos set first dk-put-widget "Ada" 'author set deck-write =text ["author:\"Ada\"" "go:{\"type\":\"button\",\"size\":[60,20],\"pos\":[70,8]," "\n{card:next}\n"] (=part text part find (fail) else drop) each
 "{card:a}\nimage:\"%%IMG0/////wA=\"" deck-read {'ok (drop) 'no (print)} case
 "{card:a}\nimage:\"%%IMG3AAgAAgI0PDSSyGUB\"" deck-read (fail) else drop (0 peek (fail) else .image .pixels len) 'cards ask print
 -- what lilt does not survive, or does not read as lines: a name of 63 bytes that is taken, a sound that is too long, a text with a NUL. And a widget goes back to its own place
 pile (63 (drop "n" append) for) build =long [long] list none long dk-free-name =free [free len] print free 61 skip print
 ["{sounds}\ns:\"%%SND0" pile (120000 (drop "A" append) for) build "\"\n"] list "" join deck-read (fail) else drop (0 peek (fail) else .data len) 'sounds ask print
 ["{deck}\nname:\"ab" [0 itob] list "cd\"\nauthor:\"x\"\n"] list "" join deck-read (fail) else drop 'name of print 'author of print
 "{card:a}\n{widgets}\na:{\"type\":\"button\"}\nb:{\"type\":\"button\"}\nc:{\"type\":\"button\"}\n" deck-read (fail) else drop
 2 dk-widget-at "z" 'name set 2 dk-put-widget 3 (=i i dk-widget-at .name print) for
 "" deck-read (fail) else drop deck-write out) build drop"""
DECKED = """tests/lil/whole as Decker writes it
tests/lil/broken as Decker writes it
11
next
[10 60]
g
deck: expected 268435456 pixels at most in all images together, got 4295014961. Fix: make its images smaller
16
[63]
n2
80000
ab

a
b
z
{deck}\nversion:1\ncard:0\nsize:[512,342]\n\n{card:home}\n\n"""
def decked(_):
    r = subprocess.run([BINS[0], "tests/lil/whole", "tests/lil/broken"], input=DECK, capture_output=True, text=True, timeout=60)
    if (r.returncode, r.stdout, r.stderr) != (0, DECKED, ""): return f"deck.slap: wanted {DECKED!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-3000:]!r}"
# a deck of Decker in use: typed in, dragged, clicked, drawn on and left for the next card, and packed after each 5 lines and each `pack`. The scripts of the card `kept` hold in each way that there is on to something that only a pack could lose, and its last one holds a picture of 30 MB, which a pack takes, and then values that it does not. The pictures are those of Decker itself, whose
# program in C showed the same ones for this deck and these events
USED = r"""{deck}
version:1
card:0
size:[120,80]
script:"deck.0"

{script:deck.0}
on double x do x+x end
{end}

{card:home}
{widgets}
push:{"type":"button","size":[40,16],"pos":[4,4],"script":"home.0","text":"Go"}
text:{"type":"field","size":[60,16],"pos":[50,4],"style":"plain"}
far:{"type":"slider","size":[106,13],"pos":[4,24],"script":"home.1","interval":[0,10],"value":3}
draw:{"type":"canvas","size":[40,30],"pos":[4,44],"script":"home.2"}
list:{"type":"grid","size":[60,30],"pos":[50,44],"widths":[20,20],"format":"si","value":{"a":["x","y"],"b":[1,2]}}
grow:{"type":"canvas","size":[4,3],"pos":[4,76],"animated":1,"script":"home.3"}

{script:home.0}
on click do
 text.text:"%s %i" format text.text,double[far.value]
 play["nothing"]
end
{end}

{script:home.1}
on change x do push.text:x end
{end}

{script:home.2}
on click p do me.line[(0,0) p] end
on release p do go["next" "SlideLeft"] end
{end}

{script:home.3}
on view do me.size:me.size+(1,0) me.animated:me.size[0]<30 end
{end}

{card:next}
script:"next.0"
{widgets}
w:{"type":"field","size":[90,16],"pos":[20,20]}
ask:{"type":"button","size":[40,16],"pos":[20,50],"script":"next.1","text":"Ask"}

{script:next.0}
on view do
 i:image[(4,4)]
 w.data:i,i
 w.text:"%s %i %s" format sys.version,(count w.text),typeof last w.data
end
{end}

{script:next.1}
on click do
 a:alert["Who?" "string"]
 b:alert["Which?" "choose" ("a","b") "b"]
 ask.text:"%s %s" format a,b
end
{end}

{contraption:part}
size:[20,20]
attributes:{"name":["a","b"],"label":["A","B"],"type":["bool","string"]}

{card:odd}
{widgets}
f:{"type":"field","size":[118,40],"pos":[1,39],"style":"plain"}
say:{"type":"button","size":[10,10],"pos":[1,1],"script":"odd.0"}
keep:{"type":"button","size":[10,10],"pos":[12,1],"script":"odd.1"}
call:{"type":"button","size":[10,10],"pos":[23,1],"script":"odd.2","shortcut":"c"}
halt:{"type":"button","size":[10,10],"pos":[34,1],"script":"odd.3"}
over:{"type":"button","size":[10,10],"pos":[45,1],"script":"odd.4"}
gone:{"type":"button","size":[10,10],"pos":[56,1],"script":"odd.5"}
turns:{"type":"canvas","size":[20,10],"pos":[67,1],"script":"odd.6","animated":1}
tiny:{"type":"slider","size":[5,3],"pos":[90,2],"show":"transparent","style":"vert","interval":[5,5]}
low:{"type":"field","size":[30,24],"pos":[88,12],"scrollbar":1,"style":"plain","value":"one two three"}
g:{"type":"grid","size":[86,26],"pos":[1,12],"script":"odd.7","headers":0,"scrollbar":0,"bycell":1,"widths":[20,20],"value":{"a":[3,1],"b":["x","y"]}}
kept:{"type":"grid","size":[10,10],"pos":[108,1],"show":"none"}

{script:odd.0}
on click do
 low.pattern:47.9
 a:array[8 "u8"] a[2]:5
 n:0 brush[on seen dx dy frame p do n:n+1 image[2,2] end]
 f.text:"" fuse (on show x do "%j" format list x end)@(a.slice[(1,9)][(0,9)]),(list low.pattern,deck.version,gamepad.a,(array["hello"]).size,n),(list rtext.index["abc" 1]),(list deck.remove[3],deck.add[nil],f.step,deck.show,count deck.contraptions.part.attributes)
end
{end}

{script:odd.1}
k:1
on click do
 n:2
 on up x do n:n+1 (x*n)+k end
 kept.value:insert k with eval["n:3 on g x do n:n+1 x*n end g"].value (list up) dict (list 7) end
end
{end}

{script:odd.2}
on click do
 f.text:"%i %i" format kept.value.k[0][4],(first keys kept.value.k[1])[4]
end
{end}

{script:odd.3}
on click do
 f.text:"one" panic[] f.text:"two"
end
{end}

{script:odd.4}
on click do
 brush[on slow dx dy frame p do each x in range 100 y:x end image[2,2].map[0 dict 1] end]
 brush[on fast dx dy frame p do image[2,2].map[0 dict 1] end]
 turns.brush:"slow" turns.line[(0,0) (1,1)] turns.brush:"fast" turns.line[(4,4) (9,4)]
 alert["Hi"] f.text:"over"
end
{end}

{script:odd.5}
on click do
 d:deck.cards.home.widgets.draw d.pattern:29 d.rect[(0,0) (30,20)]
 deck.remove[card]
end
{end}

{script:odd.6}
on view do i:me.copy[] i.translate[(1,0) 1] me.paste[i] end
{end}

{script:odd.7}
on click do f.text:f.text,"k" end
{end}

{card:kept}
script:"kept.card"
{widgets}
f:{"type":"field","size":[118,48],"pos":[1,31],"style":"rich"}
a:{"type":"button","size":[10,10],"pos":[1,1],"script":"kept.0"}
b:{"type":"button","size":[10,10],"pos":[12,1],"script":"kept.1"}
c:{"type":"button","size":[10,10],"pos":[23,1],"script":"kept.2"}
e:{"type":"button","size":[10,10],"pos":[45,1],"script":"kept.4"}
w:{"type":"field","size":[30,16],"pos":[1,13],"style":"plain","script":"kept.5"}
t:{"type":"canvas","size":[4,4],"pos":[115,1],"show":"none","animated":1,"script":"kept.3"}
g:{"type":"button","size":[10,10],"pos":[56,1],"script":"kept.6"}
h:{"type":"button","size":[10,10],"pos":[67,1],"script":"kept.7"}

{script:kept.card}
on loop x do if x.size~300 x end end
{end}

{script:kept.0}
on ink n do image[n,n].map[0 dict 1] end
on later p do
 q:ink[3]
 sleep[1]
 f.text:f.text,"%j" format list (list p.hist),list q.hist
end
on click do
 a:array[16 "u8"] b:a.slice[4,8] a[9]:6
 m:ink[6].copy
 on busy z do z:ink[4] each i in range 14000 i end z.size end
 n:2
 on up y do n:n+y end
 on far do sleep[1] up[3] n end
 x:(list ink[5]),(list (on h y do y+n end)),(list far[])
 k:eval["p:image[3,3] on look do p.size end look" ("image","zz") dict (list image),1].value
 b[1]:77 a:0
 each i in range 4 image[9,9] end sleep[1]
 f.text:"%j" format list (list x[0].hist),x[1][4],x[2],b[1],b[5],(list m[].size),(list busy[]),list k[]
 w.event["later" ink[2]] w.event["later" ink[4]]
 me.event["later" ink[7]]
end
{end}

{script:kept.1}
on click do
 play[sound[each v in range 700 v%90 end]]
 s:sound[each v in range 300 v%70 end] play[s "loop"] s[3]:99 s:0
 v:alert["Which?" "choose" ("b","c") dict image[3,3],image[4,4]]
 f.text:v.size sleep[4]
 play[0 "loop"]
end
{end}

{script:kept.2}
on click do
 go["last" (on tr c a b t do c.paste[b] c.paste[a 0,0,(120*t),80] end) 4]
end
{end}

{script:kept.4}
on click do
 f.text:rtext.cat["one" image[9,9].map[0 dict 1] "two"]
end
{end}

{script:kept.5}
sleep[1]
on later p do sleep[1] f.text:f.text,"w%j" format list p.size end
{end}

{script:kept.6}
on click do
 o:deck.add["card" "off"] w:o.add["field" "in"] i:image[2,2]
 deck.remove[o] o:0
 sleep[1]
 each j in range 4 deck.cards.last.add["field"] image[9,9] end
 f.text:"%j" format list (list w.parent.name),(list w.name),list i.size
end
{end}

{script:kept.7}
on click do
 y:image[6000,5000]
 sleep[3]
 x:list 1 each i in range 24 x:(list x),(list x) end
 sleep[3]
 f.text:"%j" format list (count x),y.size
end
{end}

{script:kept.3}
on view do card.remove[card.add["field"]] end
{end}

{card:last}
{widgets}
t:{"type":"field","size":[60,16],"pos":[30,30],"style":"plain","value":"last"}
"""
USES = "tick 2, dump, move 60 10, tick 1, down, tick 1, up, tick 1, text hé, tick 1, dump, move 80 30, tick 1, down, tick 1, move 90 30, tick 1, up, tick 1, dump, move 10 10, tick 1, down, tick 1, up, tick 1, dump, move 30 60, tick 1, down, tick 2, dump, up, tick 20, dump, tick 20, dump, move 30 55, tick 1, down, tick 1, up, tick 3, dump, text me, tick 1, dump, keyup 27, tick 3, dump, keydown 1073741906, tick 2, dump, keydown 13, tick 3, dump, go odd, tick 2, move 5 5, down, tick 1, up, tick 2, dump, move 17 5, down, tick 1, up, tick 2, tick 2, keydown 99, tick 1, dump, keyup 99, tick 3, dump, packs, tick 50, packs, move 40 5, down, tick 1, up, tick 2, dump, move 95 20, down, tick 1, up, tick 2, text b, keydown 1073741905, tick 1, dump, move 30 20, down, tick 1, up, tick 2, down, tick 1, up, tick 2, text long, tick 2, dump, tick 3, keyup 27, tick 1, keydown 1073741905, tick 2, dump, move 50 5, down, tick 1, up, tick 2, text z, tick 1, dump, keydown 13, tick 2, dump, move 61 5, down, tick 1, up, tick 2, tick 2, dump, go home, tick 5, dump, tick 1, drew, tick 1, drew, tick 1, drew, tick 1, drew, dump, tick 4, dump, go kept, tick 2, pack, tick 6, packs, pack, tick 6, packs, move 5 5, down, tick 1, up, tick 1, pack, tick 1, pack, tick 1, pack, tick 1, pack, dump, tick 1, pack, tick 1, pack, tick 4, dump, move 50 5, down, tick 1, up, tick 1, pack, move 20 45, down, tick 1, up, text hé, pack, dump, move 15 5, down, tick 1, up, tick 1, pack, tick 1, pack, keydown 1073741905, tick 1, keydown 13, tick 1, pack, tick 1, pack, dump, tick 1, pack, tick 3, move 60 5, down, tick 1, up, tick 1, pack, tick 2, dump, move 27 5, down, tick 1, up, tick 1, pack, tick 1, pack, dump, tick 1, pack, tick 4, go kept, tick 1, move 67 5, down, tick 1, up, tick 1, packs, tick 4, packs, tick 4, dump".split(", ")
# the pictures are Decker's own, whose panic[] leaves the deck, so it drew them without. The deck packs into as much after 50 turns that each make a picture as before them
def deck_used(_):
    for name, text in (("used.deck", USED), ("used.events", "\n".join(USES) + "\n")):
        with open(f"{TMP}/{name}", "w") as f: f.write(text)
    with open("tests/decker-play.slap") as f: r = subprocess.run([BINS[0], f"{TMP}/used.deck", f"{TMP}/used.events", f"{TMP}/used", "5"], stdin=f, capture_output=True, timeout=60)
    said, heard, rest = b"", b"", r.stdout
    while (at := rest.find(b"pcm ")) >= 0:
        head, body = rest[at:].split(b"\n", 1)
        size = int(head.split()[2])
        said, heard, rest = said + rest[:at], heard + head + body[:size], body[size + 1:]
    said = (said + rest).decode().split()
    packs, drew = [w for w in said if w not in ("true", "false")], [w for w in said if w in ("true", "false")]
    if r.returncode or r.stderr or len(packs) != 6 or packs[0] != packs[1] or packs[2] != packs[3] or packs[4] == "-1" or packs[5] != "-1": return f"decker.slap: wanted the bytes of two packs, as many each, twice, then one with a large picture, and -1 for one that is given up, got {packs}, exit {r.returncode} {r.stderr[-3000:]!r}"
    if sorted(drew) != ["false"] * 3 + ["true"]: return f"decker.slap: wanted one new picture in four turns of a pattern that changes, got {drew}"
    got = [hashlib.sha256(open(f"{TMP}/used{i}", "rb").read()).hexdigest()[:8] for i, line in enumerate(USES) if line == "dump"] + [hashlib.sha256(heard).hexdigest()[:8]]
    if got != (want := "535de754 4342b7fc a81a6969 ffb2c754 15b48d88 9e42aef9 2301e3c4 987ba9a1 987ba9a1 68d21b34 1a48de14 e0918e18 e4b1fa93 60466c7e 37d3c7c4 1087c5ea 18dfda7c 8c331721 07934990 acaf51e2 b4850cad ca89d91d 1007ff1e 1007ff1e 36b041bb dbddb797 e16ef5cd ca89d91d 5989a11e 71f0b9b1 5d352614 8d158c86 37c1382d".split()): return f"decker.slap: wanted pictures and the sound {want}, got {got}"
# no two libraries give one name, so a program can import them all. lua.slap, uxn.slap and dusk.slap are each a whole machine
def together(_):
    libs = [f'"./{f}" import\n' for f in sorted(glob.glob("examples/lib/*.slap")) if not f.endswith(("lua.slap", "uxn.slap", "dusk.slap"))]
    for order in (libs, libs[::-1]):
        r = subprocess.run([BINS[0], "--headless"], input="".join(order) + "1 print", capture_output=True, text=True, timeout=60)
        if r.stdout != "1\n": return f"the libraries in one program: {r.stderr[-300:]!r}"
# a program and the files around it, by their paths, and what it prints, or its error up to the line that it shows. Each runs from its
# own file, and through a pipe in its directory
NODES = "'node [{'size int}] type\n(=n {'size n}) =node-of\n0 =ZERO\n[node] [int] (.size) effect =size-of\n\"made \" out\n"
JSON = '"./nodes.slap" import\n(node-of size-of) =via\n[int] [int] (=n n 0 eq (7) (n 1 sub down) if) effect =down\n(0 get (fail) else) =first\n'
IMPORTS = [
({"a.slap": '"./lib/json.slap" import\n3 via print 5 down print', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "made 3\n7\n"),
# text and comments that hold the words of an import, and one with nothing between
({"a.slap": '"a" -- import\n=x -- "./no.slap" import ----------------------------------------------\n"./b.slap"import -- why\n"./c.slap" -- and\nimport y z add print', "b.slap": "1 =y", "c.slap": "2 =z"}, "3\n"),
# a file is read and run once, whichever paths lead there, and its types are one type
({"a.slap": '"./lib/json.slap" import "./lib/nodes.slap" import "./lib/../lib/nodes.slap" import\n[node list] [int] (len) effect =many [3 node-of] list many ZERO add 3 via add print', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "made 4\n"),
# a file may use a name that one of its imports keeps to itself
({"a.slap": '"./lib/json.slap" import\n(1) =node-of node-of print', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "made 1\n"),
({"b/a.slap": '"../lib/nodes.slap" import ZERO print', "lib/nodes.slap": NODES}, "made 0\n"),
({"a.slap": '\n"./lib/json.slap" import\n3 node-of print', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "-- line 3: 'node-of' is not defined here. lib/nodes.slap defines it, and a file sees only what it imports itself"),
({"a.slap": '1 =via\n"./lib/json.slap" import', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "-- line 2: 'via' is defined twice for this file: in lib/json.slap, and in line 1"),
({"a.slap": '"./lib/json.slap" import\n1 =via', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "-- line 2: 'via' is already defined in lib/json.slap, line 2"),
({"a.slap": '"./b.slap" import\n"./c.slap" import', "b.slap": "1 =x", "c.slap": "\n2 =x"}, "-- line 2: 'x' is defined twice for this file: in c.slap, and in b.slap, line 1"),
({"a.slap": '"./b.slap" import', "b.slap": '1 =x\n\n"a" x add print'}, '-- b.slap, line 3: add: expected int, got str\n\n    "a" x add print\n          ^^^'),
({"a.slap": '"./lib/json.slap" import [] list first', "lib/json.slap": JSON, "lib/nodes.slap": NODES}, "-- lib/json.slap, line 4: fail got {'of 0 'place 0}"),
({"a.slap": '"./b.slap" import', "b.slap": '"./a.slap" import'}, "leads here by its own imports"), ({"a.slap": '"./a.slap" import'}, "leads here by its own imports"),
({"a.slap": '"./b.slap" import', "b.slap": '"./c.slap" import', "c.slap": '"./b.slap" import'}, "-- c.slap, line 1: \"./b.slap\" is a file that leads here by its own imports"),
({"a.slap": '"./b.slap" import', "b.slap": "1 2.0"}, "-- line 1: b.slap leaves [int float] on the stack"), ({"a.slap": '1 "./b.slap" import', "b.slap": ""}, "import needs an empty stack, and it holds [int]"),
({"a.slap": '"./b.slap" import', "b.slap": "'f [int] [int] effect"}, "-- b.slap, line 1: 'f has an effect but no body"), ({"a.slap": '"./b.slap" import', "b.slap": "\n(1 2"}, "-- b.slap, line 2: the text ends before the closing )"),
({"a.slap": '"./b.slap" import', "b.slap": "1 =x\n2 \0"}, "-- b.slap, line 2: the program holds a NUL byte"),
({"a.slap": '("./b.slap" import) =f', "b.slap": ""}, "import stands outside of all brackets"), ({"a.slap": '"b.slap" import', "b.slap": ""}, "import takes a path that starts with ./ or ../"), ({"a.slap": "import"}, "import needs a written path"),
({"a.slap": '"./b.slap" import'}, "No such file or directory"), ({"a.slap": '"./b" import', "b/c": ""}, "Is a directory"), ({"a.slap": "1 =import"}, "already defined by the language"),
({f"f{i}.slap": f'"./f{i+1}.slap" import' if i < 150 else "" for i in range(151)}, "imports that lead to imports, more than 100 deep"),
({f"f{i}.slap": f'"./f{(i + 1) % 101}.slap" import' for i in range(101)}, "leads here by its own imports"),
]
def imports(c):
    files, want = {p: harness.given(x) for p, x in c[0].items()}, c[1]; d = tempfile.mkdtemp(dir=TMP)
    for path, text in files.items():
        os.makedirs(os.path.dirname(f"{d}/{path}"), exist_ok=True)
        with open(f"{d}/{path}", "w") as f: f.write(text)
    main = next(iter(files)); home = os.path.dirname(f"{d}/{main}"); bad = not want.endswith("\n"); cyclic = "leads here" in want
    for b in BINS:
        with open(f"{d}/{main}") as f: whole = subprocess.run([os.path.abspath(b)], stdin=f, cwd=d, capture_output=True, text=True, timeout=60)
        piped = subprocess.run([os.path.abspath(b)], input=files[main], cwd=home, capture_output=True, text=True, timeout=60)
        # a heredoc: some shells put it in a file that has no name any more
        with tempfile.TemporaryFile("w+", dir=TMP) as f: f.write(files[main]); f.seek(0); here = subprocess.run([os.path.abspath(b)], stdin=f, cwd=home, capture_output=True, text=True, timeout=60)
        for r in [whole] + [piped, here] * (not cyclic and home == d):
            if r.returncode != bad or want not in r.stderr if bad else (r.returncode, r.stdout, r.stderr) != (0, want, ""): return f"{files}: wanted {want!r}, got exit {r.returncode} {(r.stdout + r.stderr)[-500:]!r}"
# a player reads chunk after chunk: each turn must let go of its own, 32 KiB of pcm a time here, and what the decoder made on the way
def plays(_):
    for lib, turns, size, most in (("wav", 200, 17640, 200000), ("flac", 200, 17640, 200000), ("mp3", 20, 23040, 200000)):
        code = f"""args 0 peek (fail) else swap drop read (fail) else 'file let file {lib}-open (fail) else 0 (dup {turns} lt) ('i let 'd let file file d 0 {lib}-seek {lib}-next (fail) else len {size} expect i inc) while drop drop"""
        r = subprocess.run([BINS[0], "--show", "tests/audio/tone." + lib], input=harness.source(lib) + code, capture_output=True, text=True, timeout=60)
        held = [int(n) for n in re.findall(r"held at most (\d+) bytes", r.stdout)]
        if r.returncode or not held or max(held) > most: return f"{turns} chunks of {lib}-next: held {held}, {(r.stdout[-300:] + r.stderr[-300:])!r}"
def main():
    if subprocess.run(["make", "-s", "slap", "slap-asan"]).returncode: sys.exit("run_slap: slap.c does not compile")
    # the window code compiles where SDL2 is installed. The tests run without a window
    window_code = subprocess.Popen(["sh", "-c", f"cc -std=gnu99 -Wall -Wextra -Wno-misleading-indentation -Werror -fsyntax-only -DSLAP_SDL $(pkg-config --cflags openssl) $(sdl2-config --cflags) slap.c"]) if shutil.which("sdl2-config") else None
    os.makedirs(TMP + "/dir/a b"); os.symlink(os.path.abspath("fonts"), TMP + "/fonts")
    with open(TMP + "/ok.json", "w") as f: f.write(DOC)
    with open(TMP + "/beep.ch8", "wb") as f: f.write(bytes.fromhex("601ef018a050c01fc10fd015120c"))
    # 30 frames a second, with a colour for each button and the secret colours, and then 60, where btnp repeats
    for name, cart in (("keys", "n = 0\nfunction _draw() n += 1 pal(9, 135, 1) pal(3, 129, 1) cls(1) for i = 0, 5 do if btn(i) then rectfill(i * 20, n, i * 20 + 9, 60, 7) end end for i = 0, 15 do pset(i * 8, 127, i) end end"),
        ("held", "n, h = 0, 0\nfunction _update60() n += 1 if btnp(0) then h += 1 printh(n) end end\nfunction _draw() cls(h * 5) end")):
        with open(f"{TMP}/{name}.p8", "w") as f: f.write(f"pico-8 cartridge\n__lua__\n{cart}\n")
    with open(TMP + "/none.xml", "w") as f: f.write("<feed><title>None</title></feed>")
    for name, state in (("kept", {"mid": "gone.mid", "font": "pz.sf2"}), ("feeds", {"read": ["http://example.com/old", "http://example.com/slap/slices"]}), ("audio", {"dir": "songs", "track": "a.flac", "ms": 30}), ("cal", {"events": [day(2026, 10, 24, "Tea"), day(2026, 10, 23, "one"), day(2026, 9, 30, "\u00e9"), day(2025, 10, 23, "old")]}), ("book", books(("x", 1, 2), ("book.txt", 3, 2)))):
        with open(f"{TMP}/{name}.cbor", "wb") as f: f.write(cbor(state))
    with open(TMP + "/book.txt", "w", newline="") as f: f.write("A book\tof words\r\n\n\n" + " ".join("word" * (i % 5) + "\u00e9" * (i % 3) + str(i) for i in range(300)) + "\n" + "x" * 90 + " end\n\nlast  words\n" * 3)
    # two channels with a note of 2.5 seconds each, for the pizzicato font, which holds program 45 alone
    os.mkdir(f"{TMP}/fonts-of-midi")
    for name in ("pz.sf2", "a.sf2"): os.symlink(os.path.abspath("tests/audio/pizzicato.sf2"), f"{TMP}/fonts-of-midi/{name}")
    for name, to in (("sample.xml", "examples/feeds/sample.xml"), ("atom.xml", "examples/feeds/sample-atom.xml"), ("pz.sf2", "tests/audio/pizzicato.sf2")): os.symlink(os.path.abspath(to), f"{TMP}/{name}")
    track = bytes([0, 255, 81, 3, 38, 37, 160, 0, 192, 45, 0, 195, 45, 0, 144, 60, 100, 0, 147, 64, 90, 131, 96, 128, 60, 64, 0, 147, 64, 0, 0, 255, 47, 0])
    # the second has nothing in the hall, which would go on for seconds
    for name, track in (("song", track), ("tune", bytes([0, 176, 91, 0, 0, 179, 91, 0]) + track)):
        with open(f"{TMP}/{name}.mid", "wb") as f: f.write(b"MThd" + bytes([0, 0, 0, 6, 0, 0, 0, 1, 1, 224]) + b"MTrk" + len(track).to_bytes(4, "big") + track)
    # one track whose rate play refuses, one of 12 s whose chunks last a second each, and one that is damaged near its end
    os.mkdir(TMP + "/songs"); flac = open("tests/audio/tone.flac", "rb").read()
    shutil.copy("tests/audio/tone.flac", TMP + "/songs/a.flac"); shutil.copy("tests/audio/bad/rate4k.wav", TMP + "/songs/b.wav"); shutil.copy("tests/audio/tone.mp3", TMP + "/songs/e.mp3")
    with wave.open(TMP + "/songs/c.wav", "wb") as f: f.setparams((1, 1, 8192, 0, "NONE", None)); f.writeframes(bytes(i * 7 % 256 for i in range(12 * 8192)))
    with open(TMP + "/songs/d.flac", "wb") as f: f.write(flac[:-8] + bytes([flac[-8] ^ 255]) + flac[-7:])
    for i in range(1, 6):
        with open(f"{TMP}/pad{i}", "w") as f: f.write("some\ntext\nin a note")
    for name, rom in (("brk", b"\0"), ("long", b" " * 65281)):
        with open(f"{TMP}/{name}.rom", "wb") as f: f.write(rom)
    first, last = (int(a) for a in sys.argv[1:3]) if len(sys.argv) > 2 else (0, 30)
    progs = [("expect", ["hello", "world", TMP + "/expect"], "expect-ok", 0), ("sieve", [], "[2 3 5 7 11 13 17 19 23 29 31 37 41 43 47]", 0), ("dict-run", [], "dict-selftest-ok", 0), ("arm64-run", [], "arm64-selftest-ok", 0), ("riscv-run", [], "riscv-selftest-ok", 0), ("x86-run", [], "x86-selftest-ok", 0), ("codec-run", [], "codec-selftest-ok", 0), ("strings-run", [], "strings-selftest-ok", 0), ("time-run", [], "time-selftest-ok", 0), ("uuid-run", [], "uuid-selftest-ok", 0), ("rows-run", [], "rows-selftest-ok", 0), ("stats-run", [], "stats-selftest-ok", 0), ("parser-run", [], "parser-selftest-ok", 0), ("web-run", [], "web-selftest-ok", 0), ("cli-run", [], "cli-selftest-ok", 0), ("random-run", [], "random-selftest-ok", 0), ("url-run", [], "url-selftest-ok", 0), ("csv-run", [], "csv-selftest-ok", 0), ("lists-run", [], "lists-selftest-ok", 0), ("tree", [], "[20 30 40 50 70]\n50\n30\n20\n40\n70\n", 0), ("loop", [], "'frame 50000", 0), ("json-run", [], "json-selftest-ok", 0), ("cbor-run", [], "cbor-selftest-ok", 0), ("xml-run", [], "xml-selftest-ok", 0), ("rss-run", [], "rss-selftest-ok", 0), ("json-run", [TMP + "/ok.json"], DOC.replace("-3e2", "-300.0").replace("\\u20ac\\ud83d\\ude00", "€😀") + "\n", 0),
        ("flac-run", [], "flac-selftest-ok", 0), ("mp3-run", [], "mp3-selftest-ok", 0), ("wav-run", [], "wav-selftest-ok", 0), ("synth-run", [f"{TMP}/damaged-font"], "synth-selftest-ok", 0), ("http-run", [], "http-selftest-ok", 0), ("formats-run", [], "formats-selftest-ok", 0), ("png-run", [], "png-selftest-ok", 0), ("uxn-run", [], "uxn-selftest-ok", 0), ("ui-run", [], "ui-selftest-ok", 0), ("clock-app-run", [], "clock-selftest-ok", 0), ("cal-app-run", ["x"], "cal-selftest-ok", 0), ("book-app-run", ["no.cbor", "readme.md"], "book-selftest-ok", 0), ("midi-run", [], "midi-selftest-ok", 0), ("midi-app-run", [TMP + "/tune.cbor", TMP + "/tune.mid", TMP + "/fonts-of-midi/pz.sf2"], "midi-app-selftest-ok", 0), ("audio-app-run", ["no.cbor", "tests/audio"], "audio-selftest-ok", 0), ("chip8-run", [], "chip8-selftest-ok", 0), ("uxn-run", [TMP + "/brk.rom", "1"], "INS 0\nPAL 000000000000\nUXNDUMP\n000", 0), ("uxn-run", [TMP + "/brk.rom", "1x"], "expected a frame count of digits as argument 2, got 1x", 1),
        ("uxn-run", [TMP + "/long.rom"], "expected a ROM of at most 65280 bytes", 1), ("uxn-run", [TMP + "/no.rom"], "uxn: cannot read ", 1), ("lua-sdl", ["tests/lua/closure.lua"], "lua-sdl: give a .p8 cart or a tic80 cart (a .lua file with a line `-- script: lua`), and no frame count", 1), ("lua-sdl", ["tests/tic80/draw.lua", "2"], "lua-sdl: give a .p8 cart or a tic80 cart", 1)]
    luas = lua_cases()
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        # the slowest cases go first
        sung = [p for p in progs if p[0] in ("midi-run", "synth-run", "midi-app-run")]; songs = ex.map(program, sung); itself = ex.map(slap_self, [0])
        lines = ex.map(by_line, BINS); once = ex.map(lambda f: f(0), [closed, odd_fonts, small_stack, deep_words, options, platform_rules, limits, decodes, plays, table, together, lil, decked, deck_used, huge, held, dusk_drawn, dusk_closed, slap_expects, slap_words]); plain = ex.map(lua, [c for c in luas if c[-1] == BINS[0]]); rest = [ex.map(euler, range(1, 53)), ex.map(refused, REFUSED), ex.map(slap_runs, SELF_RUNS), ex.map(slap_stops, SELF_STOPS), ex.map(slap_refuses, SELF_REFUSED), ex.map(stated, STATES), ex.map(two, TWO), ex.map(bad_rom, ROMS), ex.map(system, BINS), ex.map(dusk_runs, BINS), ex.map(dusk_stops, DUSK_STOPS), ex.map(dusk_names, DUSK_NAMES), ex.map(scale, SCALE), ex.map(imports, IMPORTS)]
        bad = [b for m in [songs, itself, lines, once, plain, *rest, ex.map(lua, [c for c in luas if c[-1] == BINS[1]]), ex.map(program, [p for p in progs if p not in sung]), ex.map(shell, SHELL), ex.map(window, WINDOWS), ex.map(lambda z: drawn(*z), [(333, 217), (640, 100)]), ex.map(cart_drawn, [("draw", 251, 300, 1), ("data", 500, 280, 2)]), ex.map(pads, [0]), ex.map(refusal, C), ex.map(marked, MARKS), ex.map(runs, RUNS), ex.map(packing, range(first, last)), ex.map(mixed, range(first, last))] for b in m if b]
        done = loose = 0
        for r in ex.map(one, range(first, last)):
            done += r == 'checked'
            if isinstance(r, tuple): bad.append("random program %d: %s\n%s\n%s\n%s" % (r[1], r[0], r[2], r[3], r[4]))
        for r in ex.map(lambda i: one(i, 1), range(2 * first, 2 * last)):
            loose += r == 'checked'
            if isinstance(r, tuple): bad.append("loose program %d: %s\n%s\n%s\n%s" % (r[1], r[0], r[2], r[3], r[4]))
    if window_code and window_code.wait(): bad.append("the window code of slap.c does not compile")
    if done < (last - first) * .9: bad.append(f"only {done} of {last - first} random programs were short enough to check")
    if loose < (last - first) * .2: bad.append(f"only {loose} of {2 * (last - first)} loose programs were accepted, so the checker refuses too much")
    for b in bad: print(b)
    print(f"run_slap: {len(progs) + 52} programs, {len(SHELL) + len(WINDOWS) + 4} window runs, {len(C) + len(REFUSED) + len(STATES) + len(ROMS) + len(DUSK_STOPS) + len(DUSK_NAMES)} refusals, {len(RUNS)} runs, {len(luas)} lua runs, {last - first} random packs, {done} random programs, {loose} of {2 * (last - first)} loose ones accepted, {len(bad)} failed")
    sys.exit(bool(bad))
if __name__ == "__main__": main()
