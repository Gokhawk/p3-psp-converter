# skinlist.py OUTDIR SHARDS [EVERY]: OUTDIR/N/skinall.bin for hyb_btltest.c 60000 and OUTDIR/names.txt; every model file of the disc that holds a skin
import mmap,struct,re,sys,os # PM1: models inside event files, missed until 2026-12-25 (PSP test 63)
DISC=os.environ.get('P3_DISC','../../disc'); BUILD=os.environ.get('P3_BUILD','build')
out,ns=sys.argv[1],int(sys.argv[2]); every=int(sys.argv[3]) if len(sys.argv)>3 else 1
rows=[]; F={c:open(DISC+'/%s.CVM'%c,'rb') for c in('DATA','BTL')}; M={c:mmap.mmap(F[c].fileno(),0,access=mmap.ACCESS_READ) for c in('DATA','BTL')}
def top(b,o):
    """end of the RMD at o: chunks one after another (the version word stays the same)"""
    e=o
    while e+12<=len(b):
        t,n,v=struct.unpack_from('<3I',b,e)
        if v>>16 not in(0x1c02,) or n>len(b)-e-12: break
        e+=12+n
    return e
for l in open(BUILD+'/p3files.txt'):
    c,p,s,n=l.rstrip('\n').split('\t'); s,n=int(s)*2048,int(n); e=p.split('.')[-1]
    if c=='BGM' or e not in('RMD','PAC','BED','FPC','PAK','EPL','PM1') : continue
    b=M[c][s:s+n]
    if not re.search(rb'\x16\x01\x00\x00....(?:..\x02\x1c)',b,re.S): continue
    if e=='RMD': rows.append((c,s,n,p)); continue
    if e=='PAC' and p.startswith('MODEL/PACK'): rows.append((c,s+256,struct.unpack_from('<I',b,252)[0],p)); continue
    step=1 if e=='PM1' else 4 # event files hold their models at any even offset
    o=0 # packed: each clump chunk (0x10) with the texture dictionaries and data next to it
    while o+12<=n:
        t,k,v=struct.unpack_from('<3I',b,o)
        if v>>16==0x1c02 and t in(0x16,0x10,0xf0f00001,0xf0f00003,0xf0f00006,0xf0f00080) and k<=n-o-12:
            e2=top(b,o)
            if b.find(b'\x16\x01\x00\x00',o,e2)>=0: rows.append((c,s+o,e2-o,p+'+%x'%o))
            o=e2+(-e2%step)
        else: o+=step
rows=rows[::every]
open(out+'/names.txt','w').write(''.join('%d %s %d\n'%(i,r[3],r[2]) for i,r in enumerate(rows)))
for k in range(ns):
    os.makedirs('%s/%d'%(out,k),exist_ok=True)
    open('%s/%d/skinall.bin'%(out,k),'wb').write(b''.join(struct.pack('<4I',('DATA','BTL').index(r[0]),r[1],r[2],i) for i,r in enumerate(rows) if i%ns==k))
print(len(rows),'models',ns,'shards')
