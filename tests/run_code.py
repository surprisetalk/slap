#!/usr/bin/env python3
"""Random programs that keep many values about: slots and records inside records, edit, ask, of, set, swap and dip of them, payloads of a case, words with an
effect, and names that are read late. The code writer leaves a value where it is until an op needs it, so these look for a place that was taken too early.
Each runs on both builds, and both must print what the oracle of run_slap.py does.

One in some thousand programs met such a bug, so after a change to the code writer run many:

python3 tests/run_code.py 1000 9000     # the programs with those seeds"""

import collections, os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(__file__))
import run_slap

K='abcdefg'
def has(t,c): return t==c if isinstance(t,str) else t[0]==c or (any(has(x,c) for _,x in t[1]) if t[0] in 'RT' else has(t[1],c))
def ts(t):
    if isinstance(t,str): return {'I':'int','F':'float','B':'bool','S':'str','Y':'byte','Q':'sym'}[t]
    if t[0]=='L': return ts(t[1])+' list'
    if t[0]=='P': return ts(t[1])+' pile'
    if t[0]=='K': return ts(t[1])+' stack'
    if t[0]=='S': return ts(t[1])+' %d slots'%t[2]
    return '{'+' '.join("'%s %s"%(k,ts(x)) for k,x in t[1])+'}'+(' either' if t[0]=='T' else '')
class G:
    def __init__(s,seed): s.r=random.Random(seed); s.c=0; s.env=[]; s.words=[]; s.head=[]; s.cost=0; s.pool=[s.ty(2) for _ in range(5)]+['I','I','S']
    def nm(s): s.c+=1; return 'v%d'%s.c
    def ty(s,d):
        r=s.r; k=r.random()
        if d==0 or k<.25: return r.choice('IIIFBSYQ')
        if k<.32: return ('L',s.ty(d-1))
        if k<.45: return ('S',s.ty(d-1),r.randint(1,4))
        if k<.8: return ('R',tuple((f,s.ty(d-1)) for f in sorted(r.sample(K,r.randint(1,4)))))
        return ('T',tuple((f,s.ty(d-1)) for f in sorted(r.sample(K,r.randint(2,3)))))
    def lit(s,t):
        r=s.r
        if t=='I': return str(r.choice([0,1,2,-1,5,300,1<<40,r.randint(-9,9)]))
        if t=='F': return r.choice(['0.5','1.0','-2.25','3.0'])
        if t=='B': return r.choice(['true','false'])
        if t=='S': return '"%s"'%''.join(r.choice('xyz ') for _ in range(r.randint(0,4)))
        if t=='Y': return '%d itob'%r.randint(0,255)
        if t=='Q': return "'q%d"%r.randint(0,3)
        if t[0]=='L': return '[%s] list'%' '.join(s.val(t[1]) for _ in range(r.randint(1,3)))
        if t[0]=='S':
            m=r.randint(0,t[2]); return '%d slots %s'%(t[2],' '.join(s.val(t[1])+' push' for _ in range(m))) if r.random()<.5 or m<t[2] else '[%s]'%' '.join(s.val(t[1]) for _ in range(m))
        # a field may be a copy of the one before it, or of a part of it
        if t[0]=='R' and r.random()<.3:
            f=list(t[1]); r.shuffle(f); o=[]; p=None
            for k,x in f:
                if p is not None and p==x and r.random()<.7: o.append("'%s dup"%k)
                elif p is not None and p[0]=='R' and any(u==x for _,u in p[1]) and r.random()<.6: o.append("'%s dup .%s"%(k,next(q for q,u in p[1] if u==x)))
                else: o.append("'%s %s"%(k,s.made(x)))
                p=x
            return '{'+' '.join(o)+'}'
        if t[0]=='R': f=list(t[1]); r.shuffle(f); return '{'+' '.join("'%s %s"%(k,s.val(x)) for k,x in f)+'}'
        if t[0]=='T': k,x=r.choice(t[1]); return '%s #%s'%(s.val(x),k)
        if t[0]=='P': return 'pile'
        if t[0]=='K': return 'stack'
    def val(s,t):
        c=[n for n,u in s.env if u==t]
        if c and s.r.random()<.5: return s.r.choice(c)
        # from a field of a named record
        c=[(n,k) for n,u in s.env if u[0]=='R' for k,x in u[1] if x==t]
        if c and s.r.random()<.5: return '%s .%s'%s.r.choice(c)
        return s.lit(t)
    # a value that is computed right there, and maybe taken out of a record
    def made(s,t):
        c={'I':'%s %s add','F':'%s %s mul','S':'%s %s cat'}.get(t) if isinstance(t,str) else None; c=c%(s.val(t),s.val(t)) if c else s.val(t)
        return c if s.r.random()<.5 else "{'a %s 'b %s} .b"%(s.val('I'),c)
    def own(s,t): return has(t,'P') or has(t,'K')
    def norm(s,st,to):
        "code taking st to to; owners must sit in the same places"
        i=0
        while i<len(st) and i<len(to) and st[i]==to[i]: i+=1
        o=[]; kept=[]
        for t in reversed(st[i:]):
            if s.own(t): return None
            if s.r.random()<.5: n=s.nm(); o.append('='+n); kept.append((n,t))
            else: o.append('drop')
        for t in to[i:]:
            if s.own(t): return None
            c=[n for n,u in kept if u==t]; o.append(s.r.choice(c) if c and s.r.random()<.8 else s.val(t))
        return ' '.join(o)
    def to(s,st,to,d,n):
        "random code from st to to"
        e=len(s.env)
        for _ in range(8):
            del s.env[e:]; x=list(st); c=s.seq(x,d,n); z=s.norm(x,to)
            if z is not None: del s.env[e:]; return c+' '+z
        del s.env[e:]; z=s.norm(st,to); return z
    def seq(s,st,d,n):
        o=[]
        for _ in range(n): o.append(s.op(st,d))
        return ' '.join(o)
    def op(s,st,d):
        r=s.r; top=st[-1] if st else None; c=['lit','lit','name'] 
        if st:
            if not s.own(top): c+=['let','dup','dup','drop']
            c+=['dipk'] if d>0 and not s.own(top) else []
            if d>0: c+=['dip','app','if','loop']
            if top[0]=='R' and top[1]: c+=['of','edit','edit','edit','ask','setk','with']*2; 
            if top[0]=='R' and top[1] and not s.own(top): c+=['at']*2
            if top[0]=='T' and d>0: c+=['case']*5
            if top[0] in 'S' and len(top)==3: c+=['spush','spop','speek','sput','count','lanes','editat']*2
            if isinstance(top,tuple) and top[0]=='P': c+=['ppush']*3+['ppeek','count','pput','pall']
            if isinstance(top,tuple) and top[0]=='K': c+=['ppush']*3+['kpop','ppeek','count','pput','pall']
            if top=='I': c+=['ar','ar','cmp']
            if top=='B': c+=['not','if']
            if isinstance(top,tuple) and top[0]=='L': c+=['get','each']
        if len(st)>1: c+=['swap']*4
        if d>0: c+=['defn','build','fn']
        ws=[w for w in s.words if st[len(st)-len(w[1]):]==w[1] or not w[1]]
        if ws: c+=['call']*5
        k=r.choice(c)
        if k in('lit','name'):
            t=r.choice(s.pool) if k=='lit' or not s.env else r.choice(s.env)[1]; st.append(t); return s.val(t)
        if k=='let': n=s.nm(); st.pop(); s.env.append((n,top)); return '='+n
        if k=='dup': st.append(top); return 'dup'
        if k=='drop': st.pop(); return 'drop'
        if k=='swap': st[-1],st[-2]=st[-2],st[-1]; return 'swap'
        if k in('dip','dipk'):
            st.pop(); e=len(s.env); b=s.seq(st,d-1,r.randint(1,3)); del s.env[e:]; st.append(top); return '(%s) dip'%b
        if k=='app': e=len(s.env); b=s.seq(st,d-1,r.randint(1,3)); del s.env[e:]; return '(%s) apply'%b
        if k=='if':
            p=''
            if top=='B': st.pop()
            else: p=s.val('B')+' '
            x=list(st); e=len(s.env); a=s.seq(x,d-1,r.randint(0,3)); del s.env[e:]; b=s.to(st,x,d-1,r.randint(0,3))
            if b is None: b=''; a=''; x=list(st)
            st[:]=x; return p+('(%s) (%s) if'%((a,b) if r.random()<.5 else (b,a)))
        if k=='loop':
            e=len(s.env); b=s.to(st,st,d-1,r.randint(1,4)); del s.env[e:]; 
            if r.random()<.5: return '%d (drop %s) for'%(r.randint(0,3),b)
            n=s.nm(); b=s.to(st,st,d-1,r.randint(1,3)); return '0 (=%s %s %s) %d (swap =j%s apply j%s) fakefor'%(n,b,n,2,n,n) if 0 else '%d (=%s %s) for'%(r.randint(0,3),n,b)
        if top and top[0]=='R' and k in('of','at','edit','ask','setk','with'):
            f=dict(top[1]); ks=list(f)
            if k=='with':
                q=[x for x in K if x not in f]
                if not q: return ''
                q=r.choice(q); t=r.choice(s.pool); c=s.val(t); f[q]=t; st[-1]=('R',tuple(sorted(f.items()))); return "%s '%s with"%(c,q)
            fk=r.choice(ks); t=f[fk]
            if k=='of':
                if s.own(t): return ''
                st.append(t); return "'%s of"%fk
            if k=='at': st[-1]=t; return '.'+fk
            if k=='setk':
                if s.own(t): return ''
                t2=t if r.random()<.5 else r.choice(s.pool); c=s.val(t2); f[fk]=t2; st[-1]=('R',tuple(sorted(f.items()))); return "%s '%s set"%(c,fk)
            e=len(s.env); below=st[:-1]; x=below+[t] if r.random()<.35 else [t]; lo=len(x)>1 or not below; pre=[] if lo and x is not below and len(x)==len(below)+1 else below
            x=list(x); b=s.seq(x,max(d-1,0),r.randint(1,4)); del s.env[e:]
            if not x: x.append('I'); b+=' '+s.val('I')
            if k=='ask': # (f) 'k ask: f leaves field then answer
                if len(x)<2: a=r.choice(s.pool); b+=' '+s.val(a); x.append(a)
                ans=x.pop(); 
                if not x: return ''
                f[fk]=x.pop(); st[:]=pre+x+[('R',tuple(sorted(f.items()))),ans]; return "(%s) '%s ask"%(b,fk)
            f[fk]=x.pop(); st[:]=pre+x+[('R',tuple(sorted(f.items())))]; return "(%s) '%s edit"%(b,fk)
        if k=='case':
            st.pop(); e=len(s.env); f=list(top[1]); r.shuffle(f); cl=[]; x=None
            for q,t in f:
                if x is None: x=st+[t]; b=s.seq(x,d-1,r.randint(0,3)); del s.env[e:]
                else:
                    b=s.to(st+[t],x,d-1,r.randint(0,3)); del s.env[e:]
                    if b is None: return 'drop' if not s.own(top) else ''
                cl.append("'%s (%s)"%(q,b))
            if s.any(st,x): pass
            st[:]=x; r.shuffle(cl); return '{%s} case'%' '.join(cl)
        if k in('spush','ppush'): return s.val(top[1])+' push' if k=='ppush' else '(count %d lt (%s push) () if) apply'%(top[2],s.val(top[1]))
        if k in('spop','kpop'): st.append(('T',(('no',('R',())),('ok',top[1])))); return 'pop'
        if k in('speek','ppeek'): st.append(('T',(('no','at'),('ok',top[1])))) ; st.pop(); st.append(top[1]); return '%d peek (drop %s) else'%(r.randint(0,2),s.val(top[1]))
        if k in('sput','pput'): return '%s %d put (drop {}) else drop'%(s.val(top[1]),r.randint(0,2))
        if k=='pall': n=s.val(('L',top[1])); return n+(' append' if r.random()<.5 else ' (push) each')
        if k=='editat':
            e=len(s.env); b=s.to([top[1]],[top[1]],d-1,2); del s.env[e:]; return '(%s) update'%b
        if k=='count': st.append('I'); return 'count'
        if k=='lanes':
            if top[1]=='I': a='[%s]'%' '.join(s.val('I') for _ in range(top[2])); return 'dup %s'%r.choice(['add','mul','sub','below (dup) apply drop drop %s'%s.lit(top),'dup =q%s q%s below q%s q%s pick'%((s.nm(),)*4) ]) if 0 else 'dup '+r.choice(['add','mul','sub'])
            return ''
        if k=='ar': o=r.choice(['add','sub','mul','max','band','neg','inc','%d swap sub'%r.randint(0,3)]); return o if o in('neg','inc') or ' ' in o else s.val('I')+' '+o
        if k=='cmp': st[-1]='B'; return s.val('I')+' '+r.choice(['lt','eq','ge','neq'])
        if k=='not': return 'not'
        if k=='get': st[-1]=top[1]; return '0 get (drop %s) else'%s.val(top[1])
        if k=='each':
            st.pop(); e=len(s.env); b=s.to(st+[top[1]],st,d-1,r.randint(1,3)); del s.env[e:]
            if b is None: st.append(top); return ''
            return '(%s) each'%b
        if k=='defn':
            n=s.nm(); j=r.randint(0,min(2,len(st))); i=st[len(st)-j:]; e=s.env; s.env=list(e); x=list(i); b=s.seq(x,d-1,r.randint(1,4)); s.env=e
            s.words.append((n,i,x)); s.scope.append(n); return '(%s) =%s'%(b,n)
        if k=='fn':
            n='g'+s.nm(); j=r.randint(0,min(2,len(st))); i=st[len(st)-j:]
            if any(s.own(t) for t in i): return ''
            e,w=s.env,s.words; s.env=[]; s.words=list(s.gw); x=list(i); b=s.seq(x,d-1,r.randint(1,4)); s.env=e; s.words=w
            if any('at' in str(t) for t in x+i): return ''
            s.head.append("'%s [%s] [%s] effect (%s) =%s"%(n,' '.join(map(ts,i)),' '.join(map(ts,x)),b,n)); s.gw.append((n,i,x)); s.words.append((n,i,x)); return ''
        if k=='call': w=r.choice(ws); st[len(st)-len(w[1]):]=w[2]; return w[0]
        if k=='build':
            q=r.choice([('P',r.choice(s.pool)),('K',r.choice(s.pool)),None])
            if q is None: q=('R',tuple(sorted({'a':('P',r.choice(s.pool)),'b':r.choice(s.pool),'d':(r.choice('PK'),r.choice(s.pool))}.items())))
            e=len(s.env); w=list(s.words); b=s.to(st+[q],st+[q],d-1,r.randint(2,6)); del s.env[e:]; s.words=w
            if b is None: return ''
            def fin(t): return ('L',t[1]) if t[0] in 'PK' and len(t)==2 and isinstance(t,tuple) else ('R',tuple((k_,fin(x)) for k_,x in t[1])) if t[0]=='R' else t
            lit=s.lit(q); tie=''.join(" (%s push) '%s edit"%(s.val(x[1]),k_) for k_,x in q[1] if isinstance(x,tuple) and x[0] in 'PK' and len(x)==2) if q[0]=='R' else ' '+s.val(q[1])+' push'
            st.append(fin(q)); return '%s (%s %s) build'%(lit,tie,b)
        return ''
    def any(s,a,b): return 0
    def program(s):
        s.scope=[]; s.gw=[]; st=[]; out=[]
        for _ in range(s.r.randint(4,12)):
            out.append(s.op(st,s.r.randint(0,3)))
        return "'terminal platform\n"+'\n'.join(s.head)+'\n'+'\n'.join(x for x in out if x)+'\n'+'print '*len(st)
# the name of a word that is defined inside brackets ends with them
def scoped(f):
    def g(s,*a):
        w=list(s.words); q=f(s,*a); s.words=w+[x for x in s.words if x[0][0]=='g' and x not in w]; return q
    return g
for m in ('to',): setattr(G,m,scoped(getattr(G,m)))
_op=G.op
def op(s,st,d):
    w=list(s.words); c=_op(s,st,d)
    if not (c.startswith('(') and c.split()[-1][:2]=='=v' and c.count(' =%s'%c.split()[-1][1:])==1 and len(s.words)==len(w)+1 and s.words[-1][0]==c.split()[-1][1:]): s.words=w+[x for x in s.words if x[0][0]=='g' and x not in w]
    return c
G.op=op

def check(seed):
    code = G(seed).program()
    runs = [subprocess.run([b], input=code, capture_output=True, text=True, timeout=60) for b in run_slap.BINS]
    a, b = ((r.returncode, r.stdout, r.stderr) for r in runs)
    if a != b or "a bug in slap" in a[2] or (a[0] and not a[2].startswith("-- ")):
        return f"seed {seed}: {str(a)[:400]}\n  the ASan build: {str(b)[:400]}\n{code}"
    if a[0]:
        return "refused"
    try:
        want = run_slap.oracle(code.replace("'terminal platform\n", "", 1))
    except RecursionError:
        return "deep"
    # an empty list of bytes prints as nothing, or "" inside. The oracle can't tell it from []
    plain = lambda text: [line or "[]" for line in text.replace('""', "[]").split("\n")]
    return "checked" if plain(want) == plain(a[1]) else f"seed {seed}: the oracle gives {want[-400:]!r}, slap {a[1][-400:]!r}\n{code}"


if __name__ == "__main__":
    first, last = (int(x) for x in sys.argv[1:3]) if len(sys.argv) > 2 else (0, 200)
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        got = list(ex.map(check, range(first, last)))
    count = collections.Counter(x for x in got if x in ("refused", "deep", "checked"))
    bad = [x for x in got if x not in ("refused", "deep", "checked")]
    if count["checked"] < (last - first) * 0.4:
        bad.append(f"only {count['checked']} of {last - first} programs were checked against the oracle")
    for x in bad:
        print(x)
    print(f"run_code: {count['checked']} random programs checked, {count['deep']} too deep for the oracle, {count['refused']} refused, {len(bad)} failed")
    sys.exit(bool(bad))
