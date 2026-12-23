"""Make a fake second recorder's 2-track WAV from a recorder WAV, for the tests:
   make_other.py RECORDER.WAV OUT_DIR  ->  OUT_DIR/R2_001.WAV (48 kHz, its tracks 1 and 3,
   starting 2.5 s into the recorder file's timecode, 20 s long, named Boom and Plant)."""
import os, struct, sys, wave
import numpy as np
src, outdir = sys.argv[1], sys.argv[2]
def chunks(path):
    d = open(path,'rb').read(); pos=12; out={}
    while pos+8 <= len(d):
        cid=d[pos:pos+4]; n=struct.unpack('<I',d[pos+4:pos+8])[0]; out[cid]=(pos+8,n); pos+=8+n+(n&1)
    return d,out
d,ck = chunks(src)
bo,bn = ck[b'bext']; bext = bytearray(d[bo:bo+bn])
tref = struct.unpack('<Q', bext[338:346])[0]
w = wave.open(src); ch=w.getnchannels(); n=w.getnframes(); rate=w.getframerate()
raw = np.frombuffer(w.readframes(n), dtype=np.uint8).reshape(n, ch, 3)
s = (raw[:,:,0].astype(np.int32) | (raw[:,:,1].astype(np.int32)<<8) | (raw[:,:,2].astype(np.int32)<<16))
s = np.where(s >= 1<<23, s - (1<<24), s)
off = int(2.5*rate)
def write(path, data, r, tr, names):
    nch = data.shape[1]
    b = bytearray(bext); b[338:346] = struct.pack('<Q', tr)
    ix = '<BWFXML><TRACK_LIST><TRACK_COUNT>%d</TRACK_COUNT>'%nch + ''.join('<TRACK><CHANNEL_INDEX>%d</CHANNEL_INDEX><INTERLEAVE_INDEX>%d</INTERLEAVE_INDEX><NAME>%s</NAME></TRACK>'%(i+1,i+1,nm) for i,nm in enumerate(names)) + '</TRACK_LIST></BWFXML>'
    ix = ix.encode(); ix += b' '*(len(ix)&1)
    v = data.astype(np.int32); v = np.where(v<0, v+(1<<24), v)
    pcm = np.stack([v&255,(v>>8)&255,(v>>16)&255],-1).astype(np.uint8).tobytes()
    fmt = struct.pack('<HHIIHH',1,nch,r,r*nch*3,nch*3,24)
    body = b'WAVE' + b'fmt '+struct.pack('<I',16)+fmt + b'bext'+struct.pack('<I',len(b))+bytes(b) + b'iXML'+struct.pack('<I',len(ix))+ix + b'data'+struct.pack('<I',len(pcm))+pcm
    open(path,'wb').write(b'RIFF'+struct.pack('<I',len(body))+body)
# A: 48k, tracks 0 and 2 of the recorder, starting 2.5 s in, 20 s long
seg = s[off:off+20*rate][:, [0,2]]
write(os.path.join(outdir, 'R2_001.WAV'), seg, rate, tref+off, ['Boom','Plant'])
