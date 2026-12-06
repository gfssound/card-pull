"""Cuts RF dropouts (short stretches of digital silence) into BOOM and DAD of a copy of 101 / 1,
for the manual's Playback and dropout-report pictures. Usage:

    python3 tools/manual/make_dropouts.py <101_T1_...WAV>

Changes the file in place (use a copy), keeping its BWF / iXML metadata.
"""
import struct
import sys

# (track number, start in seconds, length in ms)
DROPS = [(2, 8.20, 120), (2, 12.40, 200), (2, 31.00, 90), (3, 12.45, 150), (3, 20.30, 110)]


def main(path):
    with open(path, 'r+b') as f:
        head = f.read(12)
        assert head[:4] in (b'RIFF', b'RF64') and head[8:12] == b'WAVE', 'not a WAV file'
        fmt = data = None
        while True:
            h = f.read(8)
            if len(h) < 8:
                break
            cid, n = h[:4], struct.unpack('<I', h[4:])[0]
            if cid == b'fmt ':
                fmt = struct.unpack('<HHIIHH', f.read(16))
                f.seek(n - 16 + (n & 1), 1)
            elif cid == b'data':
                data = (f.tell(), n)
                break
            else:
                f.seek(n + (n & 1), 1)
        assert fmt and data, 'no fmt or data chunk'
        _, channels, rate, _, align, bits = fmt
        width = bits // 8
        start, size = data
        frames = size // align
        for track, sec, ms in DROPS:
            a = int(sec * rate)
            b = min(frames, a + int(ms * rate / 1000))
            zero = b'\0' * width
            for frame in range(a, b):
                f.seek(start + frame * align + (track - 1) * width)
                f.write(zero)
        print('%s: %d dropouts on tracks %s' % (path, len(DROPS), sorted({d[0] for d in DROPS})))


if __name__ == '__main__':
    main(sys.argv[1])
