"""A condensed disassembly of an overlay or of single functions, for reading: the literal
pools resolved, calls and sound requests on one line, GBR fields and symbols by name.

    python3 tools/overlay_dis.py extracted/usa/prs/PRG1M.BIN 0x060C0000 [seed address...|@coverage]
    FN=0601984E,0602E6E4 python3 tools/overlay_dis.py extracted/usa/files/0NIGHTS 0x06004000

Code is what can be reached from the seeds and from pointers; @coverage is a file of
tools/boss_watch.py's, whose lines are run code: a ~ marks what the demo didn't run.
Run it from the repository's root."""
import re,sys,struct,os
FN=[int(x,16) for x in os.environ.get('FN','').split(',') if x]
sys.path.insert(0,'tools')
import sh2dis
syms={}
for l in open('config/usa/symbols.txt'):
    m=re.match(r'(\S+) = (0x[0-9A-F]+);',l)
    if m: syms.setdefault(int(m[2],16),m[1])
import glob
for fn in glob.glob('config/usa/symbols/*.txt'):
    for l in open(fn):
        m=re.match(r'(\S+) = (0x[0-9A-Fa-f]+);',l)
        if m: syms[int(m[2],16)]=m[1]
syms.update({0x0601A2BC:'score_link',0x0601A27C:'score_add',0x0601A520:'score_bonus',0x060F3064:'player_obj',0x060F309C:'cam_obj'})
gbr={}
for l in open('include/game/gbr.inc'):
    m=re.match(r'\.equ (\w+),\s+(0x[0-9A-Fa-f]+)',l)
    if m: gbr.setdefault(int(m[2],16),m[1])
def nm(v):
    if v in syms: return syms[v]
    o=v-0x060FFC00
    if 0<=o<0x400: return gbr.get(o,'GBR+0x%X'%o)
    return None
path,base=sys.argv[1],int(sys.argv[2],0)
data=open(path,'rb').read(); end=base+len(data)
def w(a): return struct.unpack_from('>H',data,a-base)[0]
def l(a): return struct.unpack_from('>I',data,a-base)[0]
code={}; labels={}; pool={}
def valid(a):
    # plausible function start: 40 valid insns or until rts/bra
    for k in range(60):
        if a+2*k+2>end: return False
        ww=w(a+2*k); i=sh2dis.decode(ww,a+2*k)
        if not i or ww==0: return False
        if i.target is not None and not base<=i.target<end+4: 
            return False
        if i.mnemonic in('rts','rte') or i.kind=='jump' or i.mnemonic=='jmp': return True
    return True
todo=[]
def seed(a,why='sub'):
    if base<=a<end and not a&1:
        labels.setdefault(a,why); todo.append(a)
cov=set()
for s in sys.argv[3:]:
    if s[0]=='@':
        for l_ in open(s[1:]):
            a=int(l_.split()[0],16)
            if base<=a<end: cov.add(a); todo.append(a)
    else: seed(int(s,0),'handler')
def flow():
    while todo:
        a=todo.pop()
        while base<=a<end and a not in code:
            i=sh2dis.decode(w(a),a)
            if not i: break
            code[a]=i
            if i.kind in('branch','call','jump') and i.target is not None: labels.setdefault(i.target,'loc' if i.kind!='call' else 'sub'); (todo.append(i.target) if not(FN and i.kind=='call') else None)
            if i.kind=='pool_l': pool[i.target]=4
            if i.kind=='pool_w': pool[i.target]=2
            if i.kind=='mova': labels.setdefault(i.target,'dat')
            stop=i.kind=='jump' or i.mnemonic in('rts','rte','jmp')
            if i.delay and a+2<end:
                j=sh2dis.decode(w(a+2),a+2)
                if j:
                    code[a+2]=j
                    if j.kind=='pool_l': pool[j.target]=4
                    if j.kind=='pool_w': pool[j.target]=2
                    if j.kind=='mova': labels.setdefault(j.target,'dat')
                a+=2
            a+=2
            if stop: break
for a_ in FN: seed(a_,'FUNC')
flow()
done=set()
if FN:
    for p in pool:
        if pool[p]==4 and p+4<=end:
            v=l(p)
            if base<=v<end: labels.setdefault(v,'dat')
while not FN:
    new=[p for p in pool if pool[p]==4 and p not in done and p+4<=end]
    if not new: break
    for p in new:
        done.add(p); v=l(p)
        if base<=v<end:
            if v not in code and v not in pool and not v&1 and valid(v): seed(v,'fn?')
            else: labels.setdefault(v,'dat')
    flow()
# data words which point to code (tables)
def lab(v):
    n=nm(v)
    if n: return n
    if base<=v<end: return '%s_%08X'%({'loc':'L','sub':'f','handler':'h','fn?':'f','dat':'d'}.get(labels.get(v),'x'),v)
    return '0x%08X'%v
out=[]
if FN: end_=end
def print(x): out.append(x)
a=base
while a<end:
    if FN and a not in code:
        a+=2; continue
    if a in labels: print('%s:   ; %s'%(lab(a),labels[a]))
    if a in code:
        i=code[a]; c=''
        if i.kind in('pool_l','pool_w') and i.target+pool[i.target]<=end:
            v=l(i.target) if i.kind=='pool_l' else w(i.target)
            r=i.ops.split(',')[-1]
            if i.kind=='pool_l': t='%s,%s'%('='+lab(v),r); 
            else:
                sv=v-65536 if v>32767 else v; t='=%d(0x%X),%s'%(sv,v,r)
            print('%08X  %s\t%s'%(a,i.mnemonic,t))
        else:
            t=i.text(label=lab(i.target)) if i.target is not None else i.text()
            m=re.search(r'@\((\d+),gbr\)',t)
            if m: c='\t; '+gbr.get(int(m[1]),'GBR+0x%X'%int(m[1]))
            print('%08X  %s%s'%(a,t,c))
        a+=2
    elif a in pool:
        a+=pool[a]
    else:
        # data
        n=0; row=[]
        st=a
        while a<end and a not in code and a not in pool and n<16 and (n==0 or a not in labels):
            row.append(w(a)); a+=2; n+=2
        s=' '.join('%04X'%x for x in row)
        extra=''
        if st%4==0:
            ps=[lab((row[k]<<16)|row[k+1]) for k in range(0,len(row)-1,2) if 0x0600<=row[k]<=0x060F]
            if ps: extra='   ; '+' '.join(ps)
        print('%08X  .data %s%s'%(st,s,extra))

# ---- peepholes
import builtins
ins=[]
for x in out:
    m=re.match(r'([0-9A-F]{8})  (?!\.data)(.*)',x)
    ins.append((int(m[1],16),m[2]) if m else (None,x))
res=[];k=0
def T(j): return ins[j][1].split('\t; ')[0] if j<len(ins) and ins[j][0] else ''
while k<len(ins):
    a,t=ins[k]
    # sound macro: push r6 r5 r4 r0 pr; mov r5; mov r6; load; jsr; mov r4 ; pops
    if a and T(k)=='mov.l\tr6,@-r15' and T(k+1)=='mov.l\tr5,@-r15' and T(k+2)=='mov.l\tr4,@-r15' and T(k+3)=='mov.l\tr0,@-r15' and T(k+4)=='sts.l\tpr,@-r15' and '=snd_' in T(k+7):
        res.append((a,'SND %s(r4=%s, r5=%s, r6=%s)'%(T(k+7).split('=')[1].split(',')[0],T(k+9).split('\t')[1].split(',r')[0],T(k+5).split('\t')[1].split(',r')[0],T(k+6).split('\t')[1].split(',r')[0]))); k+=15; continue
    m=re.match(r'mov\.l\t=(\S+),r(\d+)$',T(k))
    if m and T(k+1)=='jsr\t@r'+m[2]:
        d=T(k+2); res.append((a,'CALL %s%s'%(m[1],'' if d=='nop' else '   {%s}'%d.replace('\t',' ')))); k+=3; continue
    m=re.match(r'(bsr|bra|jsr|bt/s|bf/s|jmp)\t(\S+)$',T(k))
    if m and k+1<len(ins) and ins[k+1][0]:
        d=T(k+1); res.append((a,'%s %s%s'%(m[1],m[2],'' if d=='nop' else '   {%s}'%d.replace('\t',' ')))); k+=2; continue
    if a and T(k)=='rts':
        d=T(k+1); res.append((a,'RTS'+('' if d=='nop' else '   {%s}'%d.replace('\t',' ')))); k+=2; continue
    m=re.match(r'mov\.l\t=(\S+),r0$',T(k)); 
    if m and T(k+1)=='mov.l\tr0,@-r1' and T(k+2)=='add\t#4,r1':
        res.append((a,'HANDLER = '+m[1])); k+=3; continue
    # fixed mul: dmuls.l a,b; sts mach,x; sts macl,y; xtrct x,y
    m=re.match(r'dmuls\.l\t(r\d+),(r\d+)',T(k)); q=re.match(r'sts\tmacl,(r\d+)',T(k+2)); h=re.match(r'sts\tmach,(r\d+)',T(k+1))
    if m and q and h and T(k+3)=='xtrct\t%s,%s'%(h[1],q[1]):
        res.append((a,'%s = fx(%s,%s)  ;clob %s'%(q[1],m[1],m[2],h[1]))); k+=4; continue
    # w load/store pairs: mov.X @(d,rn),r0 ; keep
    # rot macro from r12 table
    m=re.match(r'mov\t#(-?\d+),r0',T(k))
    if m and T(k+1)=='extu.b\tr0,r0' and T(k+2)=='mov.w\t@(r0,r12),r0' and '=mtx_rot' in T(k+3) and T(k+4).startswith('jsr'):
        res.append((a,'%s(w[r12+%d])'%(T(k+3).split('=')[1].split(',')[0],int(m[1])&255))); k+=6; continue
    m=re.match(r'mov\.l\t=(mtx_\w+),r2$',T(k))
    res.append((a,t)); k+=1
for a,t in res:
    if a is None: builtins.print(t)
    else: builtins.print('%s%05X %s'%('~' if cov and a not in cov else ' ',a&0xFFFFF,t.replace('\t',' ')))
