"""Execute the built firmware in s51. No STC-specific peripheral emulation."""
from pathlib import Path
import re,subprocess,sys,struct,zlib
base=Path(sys.argv[1])
symbols=base.with_suffix('.map').read_text()
loop=int(re.search(r'^C:\s+([0-9a-fA-F]+)\s+_control_poll\s',symbols,re.M)[1],16)
cmd=[f'file "{base}.hex"','set hardware port[0] 0xe1',f'break {loop:#x}','run','run','run']
idle_de=4 if '-j6' in base.name else 0
values=[('sfr[0xb0]&4',idle_de),('sfr[0xc0]&30',0),('sfr[0xc5]',0),('sfr[0xc7]',0),
        ('sfr[0x98]&0xf0',0xd0),('sfr[0xd6]',255),('sfr[0xd7]',204)]
values.extend((f'xram[{address}]',0) for address in [0xfc4c,0xffbc,0xffc4,0xffcc])
cmd.extend('expression /0 '+e for e,v in values)
cmd.append('quit')
r=subprocess.run(['s51','-q','-t','C52','-c','-'],input='\n'.join(cmd)+'\n',capture_output=True,text=True,timeout=12)
actual=[int(x,16) for x in r.stdout.splitlines() if re.fullmatch('0x[0-9a-fA-F]{8}',x)]
if actual!=[v for e,v in values]:
    print(r.stdout[-1500:]);raise SystemExit(str(actual))
print('PASS s51 control: silent idle, DE, phases, PWM enables, IAP disabled, T2 and UART1')


# Inject a completed RX frame just before parsing. The released SDCC binary
# executes the CRC, HUD serializer, fragmentation and send path unchanged.
root=base.parent
name=base
def sym(name):
    return int(re.search(r'^[CD]:\s+([0-9A-Fa-f]+)\s+_'+name+r'\s',symbols,re.M)[1],16)
def var(name):
    return int(re.search(r'^\s+([0-9A-Fa-f]{6})\s+\d+ _'+name+':',(root/'hal.rst').read_text(),re.M)[1],16)
def write(space,address,data):
    return f'set memory {space} {address:#x} '+' '.join(hex(b) for b in data)
def crc(data):
    value=65535
    for x in data:
        value^=x
        for _ in range(8):
            value=(value>>1)^ (40961 if value&1 else 0)
    return value
h=struct.pack('<4sBQQQQIII',b'HUD5',1,21,0,222,0,12,0,0)
h+=struct.pack('<I',zlib.crc32(h))
q=struct.pack('>BBBBBIIHHIH',1,65,len(h)+20,16,201,111,112,len(h),0,0,0)+h
q+=struct.pack('<H',crc(q))
bt=sym('buf')

def inject(body,fast):
    return [write('xram',bt,body),write('iram',var('count'),[len(body),0]),
            write('iram',var('fast'),[fast]),write('iram',var('ready'),[1]),
            'run', 'state', f'dump /h xram {bt} {bt+216} 16']
def frames(actions):
    cmd=[f'file "{name}.hex"','set hardware port[0] 0xe1',f'break {loop:#x}','run']+actions+['expression /0 sfr[0xb0]&4','quit']
    proc=subprocess.run(['s51','-q','-t','C52','-c','-'],input='\n'.join(cmd)+'\n',
                        capture_output=True,text=True,timeout=15,check=True)
    assert int(re.findall(r'^0x[0-9a-fA-F]{8}$',proc.stdout,re.M)[-1],16)==idle_de
    dumps=proc.stdout.split('Simulation: stopped')[1:]
    for block in dumps:
        data=bytearray()
        for line in block.splitlines():
            prefix=f'0x{bt+len(data):04x} '
            if line.startswith(prefix):
                data.extend(bytes.fromhex(line[len(prefix):len(prefix)+47]))
                if len(data)>=217:break
        yield data
ack=struct.pack('>BBBBBIIHHIH',1,65,20,16,201,111,0,0,0,112,192)
ack+=struct.pack('<H',crc(ack))
first,second=frames(inject(q,1)+inject(ack,1))
def decode(raw):
    assert raw[:2]==b'\x01A' and raw[3:5]==b'\x90\xc9'
    data=raw[:raw[2]+5]
    assert crc(data)==0
    return data[23:-2]
hud=decode(first)+decode(second)
assert len(hud)==int.from_bytes(first[19:21],'big') and b'PD-3050' in hud
assert hud[:5]==b'HUD5\x03' and zlib.crc32(hud[:-4])==int.from_bytes(hud[-4:],'little')
assert struct.unpack_from('<f',hud,51)[0]==360
a,b=frames(inject(b'C2',0)+inject(q,1))
assert a[:4]==b'?>\r\n' and b[:len(q)]==q
print('PASS s51 control: HUD5 binary response, two RTU fragments, both CRCs, GS-232 lock')

# Run the idle loop without injecting any traffic. Observe UART1 selecting
# both frame formats, then returning to 8E1. s51 is not a 1T timing model.
cmd=[f'file "{base}.hex"','set hardware port[0] 0xe1',f'break {loop:#x} 80']
for _ in range(18):
    cmd.extend(['run','expression /0 sfr[0x98]&0xf0'])
cmd.append('quit')
r=subprocess.run(['s51','-q','-t','C52','-c','-'],input='\n'.join(cmd)+'\n',
                 capture_output=True,text=True,timeout=15,check=True)
formats=[int(x,16) for x in r.stdout.splitlines() if re.fullmatch('0x[0-9a-fA-F]{8}',x)]
assert formats[0]==0xd0 and 0x50 in formats and 0xd0 in formats[formats.index(0x50)+1:]
print('PASS s51 idle listen windows: 8E1, 8N1, 8E1')


# The generic 8052 model does not implement STC voltage detection. Set its
# documented flag (or optional J12 input) and run the released shutdown path.
stimulus = 'set hardware port[1] 0xfe' if base.name.endswith('-pfail') else 'set memory sfr 0x87 0x20'
cmd = [f'file "{base}.hex"', 'set hardware port[0] 0xe1', 'set hardware port[1] 0xff',
       f'break {loop:#x}', 'run', stimulus, 'run', 'run']
off = [('sfr[0xb0]&4', 0), ('sfr[0xa0]&16', 0), ('sfr[0xa8]&16', 0),
       ('sfr[0x98]&16', 0)]
off.extend((f'xram[{address}]', 0) for address in [0xfc4c, 0xffbc, 0xffc4, 0xffcc])
cmd.extend('expression /0 ' + expr for expr, _ in off)
cmd.append('quit')
proc = subprocess.run(['s51','-q','-t','C52','-c','-'], input='\n'.join(cmd)+'\n',
                      capture_output=True, text=True, timeout=12, check=True)
actual = [int(line, 16) for line in proc.stdout.splitlines()
          if re.fullmatch('0x[0-9a-fA-F]{8}', line)]
assert actual == [value for _, value in off], proc.stdout[-1800:]
print('PASS s51 power fail: PWM, AUX and RS-485 transmission off, shutdown latched')
