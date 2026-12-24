#!/usr/bin/env python3
"""Small WAV inspector for the tests (run with python3 -I).

  wavcheck.py info FILE                 -> JSON: channels, rate, bits, frames, desc (bext description),
                                           tref, ixml (text), fmt_tag
  wavcheck.py same-audio A B            -> exit 0 if the data chunks are identical
  wavcheck.py same-channel MONO POLY K  -> exit 0 if MONO's one channel equals POLY's channel K (1-based)
"""
import json, struct, sys

def chunks(path):
    with open(path, 'rb') as f:
        d = f.read()
    out, pos = {}, 12
    rf64 = d[:4] == b'RF64'
    ds_data = None
    while pos + 8 <= len(d):
        cid = d[pos:pos + 4].decode('latin1'); n = struct.unpack('<I', d[pos + 4:pos + 8])[0]
        if cid == 'ds64':
            ds_data = struct.unpack('<Q', d[pos + 16:pos + 24])[0]
        if cid == 'data':
            if rf64 and n == 0xffffffff: n = ds_data
            out[cid] = d[pos + 8:pos + 8 + n]; break
        out[cid] = d[pos + 8:pos + 8 + n]
        pos += 8 + n + (n & 1)
    return out

def info(path):
    c = chunks(path)
    tag, ch, rate, _, align, bits = struct.unpack('<HHIIHH', c['fmt '][:16])
    b = c.get('bext', b'')
    return {'channels': ch, 'rate': rate, 'bits': bits, 'fmt_tag': tag,
            'frames': len(c.get('data', b'')) // align if align else 0,
            'desc': b[:256].split(b'\0')[0].decode('latin1'),
            'tref': struct.unpack('<Q', b[338:346])[0] if len(b) >= 346 else 0,
            'ixml': c.get('iXML', b'').decode('utf-8', 'replace')}

def channel(path, k):
    c = chunks(path)
    _, ch, _, _, align, bits = struct.unpack('<HHIIHH', c['fmt '][:16])
    bps = bits // 8; d = c['data']
    return b''.join(d[i + k * bps:i + (k + 1) * bps] for i in range(0, len(d) - align + 1, align))

if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'info':
        print(json.dumps(info(sys.argv[2])))
    elif cmd == 'same-audio':
        sys.exit(0 if chunks(sys.argv[2]).get('data') == chunks(sys.argv[3]).get('data') else 1)
    elif cmd == 'same-channel':
        sys.exit(0 if channel(sys.argv[2], 0) == channel(sys.argv[3], int(sys.argv[4]) - 1) else 1)
