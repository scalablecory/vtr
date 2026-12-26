"""Real filesystem integration with an independent Python WAV decoder."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import wave
import math
import re

# The command: the emulator's words in a cross build (linux-aarch64), then the binary.
command = [*sys.argv[1:-1], str(pathlib.Path(sys.argv[-1]).resolve())]
with tempfile.TemporaryDirectory() as directory:
    root = pathlib.Path(directory)
    source, output, config = (root / x for x in ('input.wav', 'output.wav', 'config.txt'))
    values = [int(12000*((i%31)-15)/16) for i in range(2400)]
    with wave.open(str(source), 'wb') as f:
        f.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
        f.writeframes(struct.pack('<'+'h'*len(values), *values))
    config.write_text('strength=0\noutput=pcm16\n')
    def run(*args):
        return subprocess.run([*command, *(str(x) for x in args)], capture_output=True, timeout=30)
    result=run(source, output, config)
    assert result.returncode == 0, result.stderr
    with wave.open(str(output),'rb') as f:
        assert f.getparams()[:4] == (2,2,48000,1200)
        assert list(struct.unpack('<'+'h'*len(values),f.readframes(1200))) == values
    original=source.read_bytes()
    assert run(source,source,config).returncode != 0
    assert source.read_bytes()==original
    assert run(source,output,config).returncode != 0
    output.unlink()
    config.write_text('strength=1\noutput=float32\nbass=.7\ntreble=.2\nband=80,.7,3\n')
    result=run(source,output,config)
    assert result.returncode==0,result.stderr
    data=output.read_bytes(); at=12; chunks={}
    assert data[:4]==b'RIFF' and struct.unpack_from('<I',data,4)[0]+8==len(data)
    while at<len(data):
        name=data[at:at+4]; size=struct.unpack_from('<I',data,at+4)[0]
        chunks[name]=data[at+8:at+8+size];at+=8+size+(size&1)
    assert struct.unpack_from('<H',chunks[b'fmt '])[0]==3
    assert b'fact' in chunks and len(chunks[b'data'])==len(values)*4
    assert struct.unpack_from('<I',chunks[b'fact'])[0]==len(values)//2
    actual=struct.unpack('<'+'f'*len(values),chunks[b'data'])
    assert all(abs(x)<100 for x in actual)
    assert any(abs(x-y/32768)>1e-4 for x,y in zip(actual,values))
    metered=root/'metered.wav'
    measured=run(source,metered,config,'--meter')
    assert measured.returncode==0,measured.stderr
    assert metered.read_bytes()==data
    lines=[line for line in measured.stderr.decode().splitlines() if line.startswith('meter pre-encoding')]
    assert len(lines)==2
    for channel,line in enumerate(lines):
        fields=dict(re.findall(r'(\w+)=([^ ]+)',line))
        samples=actual[channel::2]
        peak=max(abs(x) for x in samples)
        rms=math.sqrt(math.fsum(x*x for x in samples)/len(samples))
        dc=math.fsum(samples)/len(samples)
        assert int(fields['channel'])==channel and int(fields['count'])==len(samples)
        assert float(fields['peak'])==peak
        assert abs(float(fields['rms'])-rms)<=rms*2e-12
        assert abs(float(fields['dc'])-dc)<=peak*2e-12
        assert int(fields['over_unity'])==sum(abs(x)>1 for x in samples)
        assert float(fields['sample_peak_gain'])==(1/peak if peak>1 else 1)
    output.unlink()
    for encoding,width,tag in [('pcm8',1,1),('pcm24',3,1),('pcm32',4,1),('float64',8,3)]:
        config.write_text(f'strength=0\noutput={encoding}\n')
        result=run(source,output,config)
        assert result.returncode==0,result.stderr
        data=output.read_bytes();at=12;chunks={}
        while at<len(data):
            name=data[at:at+4];size=struct.unpack_from('<I',data,at+4)[0]
            chunks[name]=data[at+8:at+8+size];at+=8+size+(size&1)
        fmt=chunks[b'fmt ']; code=struct.unpack_from('<H',fmt)[0]
        if encoding in ('pcm24','pcm32'):
            assert code==0xfffe and len(fmt)==40
            assert fmt[24:40]==struct.pack('<IHH8s',tag,0,0x10,bytes.fromhex('800000aa00389b71'))
        else:
            assert code==tag
        raw=chunks[b'data'];assert len(raw)==len(values)*width
        if encoding=='float64':
            decoded=struct.unpack('<'+'d'*len(values),raw)
            assert decoded==tuple(x/32768 for x in values)
        else:
            codes=[(raw[i]-128 if width==1 else int.from_bytes(raw[i:i+width],'little',signed=True)) for i in range(0,len(raw),width)]
            if width==1:
                expected=[max(-128,min(127,int(x/256+(.5 if x>=0 else -.5)))) for x in values]
            else:
                expected=[x*(1<<(width*8-16)) for x in values]
            assert codes==expected
        output.unlink()
    # More than two channels requires an extensible fmt; preserve interleaving.
    with wave.open(str(source),'wb') as f:
        f.setparams((6,2,48000,0,'NONE','not compressed'))
        f.writeframes(struct.pack('<'+'h'*len(values),*values))
    config.write_text('strength=0\noutput=float32\n')
    result=run(source,output,config);assert result.returncode==0,result.stderr
    data=output.read_bytes();assert struct.unpack_from('<H',data,20)[0]==0xfffe
    assert struct.unpack_from('<H',data,22)[0]==6
    assert struct.unpack_from('<IHH8s',data,44)==(3,0,0x10,bytes.fromhex('800000aa00389b71'))
    at=12;payload=None
    while at<len(data):
        size=struct.unpack_from('<I',data,at+4)[0]
        if data[at:at+4]==b'data':payload=data[at+8:at+8+size]
        at+=8+size+(size&1)
    assert payload is not None and struct.unpack('<'+'f'*len(values),payload)==tuple(x/32768 for x in values)
    output.unlink()
    source.write_bytes(original)
    with wave.open(str(source),'wb') as f:
        f.setparams((1,2,48000,0,'NONE','not compressed'))
        f.writeframes(struct.pack('<hhh',-32768,0,32767))
    config.write_text('strength=0\noutput=pcm8\n')
    result=run(source,output,config);assert result.returncode==0,result.stderr
    data=output.read_bytes();assert len(data)==48 and data[-1]==0
    with wave.open(str(output),'rb') as f:
        assert f.getnframes()==3 and f.readframes(3)==bytes([0,128,255])
    output.unlink()
    # Real trailing metadata is consumed; duplicates and bytes outside RIFF fail.
    config.write_text('strength=0\noutput=pcm16\n')
    def with_trailer(trailer):
        data=bytearray(original+trailer)
        struct.pack_into('<I',data,4,len(data)-8)
        return data
    source.write_bytes(with_trailer(b'JUNK'+struct.pack('<I',1)+b'x\0'))
    result=run(source,output,config);assert result.returncode==0,result.stderr
    with wave.open(str(output),'rb') as f:
        assert list(struct.unpack('<'+'h'*len(values),f.readframes(1200)))==values
    output.unlink()
    source.write_bytes(with_trailer(b'data'+struct.pack('<I',0)))
    assert run(source,output,config).returncode!=0 and not output.exists()
    source.write_bytes(original+b'x')
    result=run(source,output,config)
    assert result.returncode!=0 and b'RIFF' in result.stderr and not output.exists()
    source.write_bytes(original[:-1])
    result=run(source,output,config)
    assert result.returncode!=0 and b'truncated' in result.stderr and not output.exists()
    source.write_bytes(original);config.write_text('unknown=1\n')
    result=run(source,output,config)
    assert result.returncode!=0 and b'configuration' in result.stderr and not output.exists()
    source.write_bytes(original)
    common='strength=.6\ngain_db=-3\noutput=float32\n'
    config.write_text(common)
    result=run(source,output,config);assert result.returncode==0,result.stderr
    baseline=output.read_bytes();output.unlink()
    config.write_text(common+'dynamics_amount=0\n')
    result=run(source,output,config);assert result.returncode==0,result.stderr
    assert output.read_bytes()==baseline
    output.unlink()
    config.write_text(common+'dynamics_amount=1\ndynamics_threshold_db=-90\n'
                      'dynamics_range_db=6\ndynamics_punch=0\n')
    result=run(source,output,config);assert result.returncode==0,result.stderr
    changed=output.read_bytes()
    def floats(data):
        at=12
        while at<len(data):
            name=data[at:at+4];size=struct.unpack_from('<I',data,at+4)[0]
            if name==b'data':return struct.unpack('<'+'f'*(size//4),data[at+8:at+8+size])
            at+=8+size+(size&1)
        raise AssertionError('missing data')
    assert max(abs(a-b) for a,b in zip(floats(changed),floats(baseline)))>1e-7
    output.unlink()
    # The two files that come with the program: a tone at full scale stays inside it.
    loud=[round(32767*math.sin(2*math.pi*40*(n//2)/48000)) for n in range(2*48000)]
    with wave.open(str(source),'wb') as f:
        f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000)
        f.writeframes(struct.pack('<'+'h'*len(loud),*loud))
    for shipped in ('default.conf','bass-dynamics.conf'):
        result=run(source,output,pathlib.Path(__file__).parent/shipped)
        assert result.returncode==0,result.stderr
        settled=floats(output.read_bytes())[48000:]
        assert max(settled)<1.001,(shipped,max(settled))
        assert shipped!='default.conf' or max(settled)>.99,max(settled)
        output.unlink()
    source.write_bytes(original)
    config.write_text('strength=0\noutput=pcm16\ndynamics_amount=1\n')
    result=run(source,output,config);assert result.returncode==0,result.stderr
    with wave.open(str(output),'rb') as f:
        assert list(struct.unpack('<'+'h'*len(values),f.readframes(1200)))==values
    output.unlink()
    for bad in ['dynamics_amount=2','dynamics_amount=.5\ndynamics_amount=.7',
                'dynamics_body_ms=1','dynamics_typo=1',
                'dynamics_amount=1\ndynamics_frequency_hz=25000']:
        config.write_text(bad)
        result=run(source,output,config)
        assert result.returncode!=0 and not output.exists()
print('WAV CLI independent PCM/float decoding, dynamics, bypass and file-failure checks passed')
