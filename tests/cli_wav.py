"""End-to-end test through the offline CLI with 13 stereo input fixtures."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

with tempfile.TemporaryDirectory(prefix="hem13_fixture_") as d:
    base = Path(d)
    exe = str(Path(sys.argv[1]).resolve())
    paths = []
    for stem in range(1, 14):
        track = base / f"stem_{stem:02d}.wav"
        with wave.open(str(track), "wb") as f:
            f.setnchannels(2)
            f.setsampwidth(2)
            f.setframerate(48000)
            f.writeframes(b"".join(struct.pack("<hh", stem*80, -stem*45) if
                                   i == 129 + stem else b"\0"*4 for i in range(522)))
        paths.append(str(track))
    output = base/"mix.wav"
    def call(args):
        return subprocess.run(args,text=True,capture_output=True)
    args=[exe,"render","--out",str(output),*paths]
    r=call(args)
    assert r.returncode == 0, r
    blob=output.read_bytes()
    assert struct.unpack_from("<HHI", blob,20)==(3,2,48000)
    start=56
    assert struct.unpack_from("<I",blob,start-4)==(522*8,), (r.stdout,len(blob),blob[:60].hex())
    for stem in range(1,14):
        assert struct.unpack_from("<ff",blob,start+(129+stem)*8)==(stem*80/32768,-stem*45/32768)
    assert struct.unpack_from("<ff",blob,start)==(0,0)
    assert call(args).returncode==1 and output.read_bytes()==blob
    missing=base/"missing.wav"
    assert call([exe,"render","--out",str(base/"bad.wav"),str(missing)]).returncode==1
    wrong=base/"wrong_rate.wav"
    with wave.open(str(wrong), "wb") as f:
        f.setparams((1,2,44100,0,"NONE","not compressed"));f.writeframes(b"\0"*16)
    assert call([exe,"render","--out",str(base/"bad_rate.wav"),paths[0],str(wrong)]).returncode==1
    print("PASS 13-stem stereo WAV positions and bit-exact neutral render after delay compensation")
    print("PASS refuses overwrite; invalid paths and sample-rate mismatch exit nonzero")
