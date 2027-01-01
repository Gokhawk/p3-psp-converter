# skinall.py LISTDIR OUTDIR: the full skinpack.bin (port_p3/skin_pack.h, SkinAllHead) and an empty skinpack.idx from LISTDIR/*/skin/<key>.bin (skinrun.sh)
import sys,os,glob,struct,re
l,o=sys.argv[1:3]; F={}
for f in glob.glob(l+'/*/skin/*.bin'):
    m=re.fullmatch(r'([0-9a-f]{8})([0-9a-f]{8})\.bin',os.path.basename(f))
    if m: F.setdefault((int(m[1],16),int(m[2],16)),f)
rows=[];sec=[]
for k in sorted(F): rows.append(k)
index=[] # sectors of up to 32 rows; equal first words stay in one sector
for i,k in enumerate(rows):
    if i%32==0: index.append([])
    index[-1].append(k)
for a,b in zip(index,index[1:]): assert a[-1][0]!=b[0][0],'equal first words cross a sector'
up=lambda x:(x+511)//512*512
at_index=512+up(len(index)*4); at=at_index+len(index)*512; body=[];ib=b''
os.makedirs(o,exist_ok=True)
with open(o+'/skinpack.bin','wb') as w:
    w.write(bytes(at))
    for s in index:
        q=b''
        for k in s:
            d=open(F[k],'rb').read()
            assert struct.unpack_from('<I',d)[0]==0x4b533450 and struct.unpack_from('<2I',d,8)==k and d[-4:]==struct.pack('<I',0x444e4553),F[k]
            q+=struct.pack('<4I',*k,at,len(d)); w.write(d); w.write(bytes(up(len(d))-len(d))); at+=up(len(d))
        ib+=q.ljust(512,bytes(1))
    w.seek(0); w.write(struct.pack('<6I',0x41533450,1,len(rows),len(index),at_index,at)); w.seek(512); w.write(b''.join(struct.pack('<I',s[0][0]) for s in index)); w.seek(at_index); w.write(ib)
assert os.path.getsize(o+'/skinpack.bin')==at
open(o+'/skinpack.idx','wb'); print(len(rows),'models',len(index),'sectors',at,'bytes')
