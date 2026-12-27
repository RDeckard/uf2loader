#!/usr/bin/env python3
"""Append an OS-owned PCVOL1 page to a dense PicoCalc UF2. Standard library only."""
import argparse
from pathlib import Path
import struct
import uuid
import zlib

START, END = b'PCVOL1\r\n', b'ENDVOL1!'
LIMIT = {1: 0x1fc000, 2: 0x3fe000}
FAMILY = {1: 0xe48bff56, 2: 0xe48bff59}

def require(ok, message):
    if not ok:
        raise ValueError(message)

def field(s, n):
    require(0 < len(s) < n and s.strip() == s and s.isascii() and s.isprintable(), 'invalid text: '+s)
    return s.encode('ascii')

def declare(data, model, identity, name, release, begin=0, end=0, abi=0, *, description="", boot_language=False):
    uid = uuid.UUID(str(identity))
    require(uid.int not in (0, (1<<128)-1), 'invalid UUID')
    require(model in LIMIT and data and not len(data)%512, 'invalid UF2 size/board')
    buf = bytearray(data)
    image = bytearray()
    pages = len(buf)//512
    dummy = int(model == 2 and struct.unpack_from('<I', buf, 28)[0]==0xe48bff57)
    count = pages-dummy
    require(count >= 16 and (count+1)*256<=LIMIT[model], 'not enough application space')
    for num in range(pages):
        p = num * 512
        header = struct.unpack_from('<8I', buf, p)
        payload = buf[p+32:p+288]
        require(header[:2] == (0x0a324655,0x9e5d5157) and
                struct.unpack_from('<I',buf,p+508)[0]==0x0ab16f30, 'invalid UF2 magic')
        if num < dummy:
            require(header[2:]==(0xa000,0x10ffff00,256,0,2,0xe48bff57) and payload==b'\xef'*256,'invalid E10')
            continue
        require(header[2:]==(0x2000,0x10000000+len(image),256,num-dummy,count,FAMILY[model]),
                'expected contiguous flash blocks of the requested family, in order')
        require(not (payload.startswith(START) or payload[116:124]==END), 'already has a declaration')
        struct.pack_into('<I', buf, p+24, count+1)
        image += payload
    if model==1:
        image[:256] = bytes(256)
        image[0x110:0x12c] = bytes(28)
    else:
        require(struct.unpack_from('<I', image, 0x138)[0]==0xffffded3, 'unsupported IMAGE_DEF')
    sp,pc = struct.unpack_from('<II', image, 256 if model==1 else 0)
    require(0x20000000<sp<=(0x20042000 if model==1 else 0x20082000) and not sp%4 and
            pc%2 and 0x10000000+(256 if model==1 else 0)<pc<0x10000000+len(image), 'vectors')
    require((begin==end==abi==0) or (0 < abi < 2**32 and begin%4096==end%4096==0 and
            len(image)+256<=begin<end<=LIMIT[model]), 'invalid range or format')
    prefix = struct.pack('<8s6I16s24s20s12s12x8s', START, model, len(image), zlib.crc32(image),
                         begin, end, abi, uid.bytes, field(name,24), field(release,20),
                         field(description,12) if description else b'', END)
    page = prefix + struct.pack('<I', zlib.crc32(prefix)) + b'\xff'*128
    buf += struct.pack('<8I256s220xI', *header[:3],0x10000000+len(image),256,count,count+1,
                       FAMILY[model],page,0x0ab16f30)
    if boot_language:
        require(abi != 0, 'boot language requires a persistent volume')
        buf[-224:-216] = b'PCLANG1\0'
    return bytes(buf)

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=Path)
    p.add_argument('output',type=Path)
    p.add_argument('--model',type=int,choices=LIMIT,required=True)
    p.add_argument('--id',type=uuid.UUID,required=True)
    p.add_argument('--name',required=True)
    p.add_argument('--release',required=True,help='Exact OS version, at most 19 ASCII characters')
    p.add_argument('--boot-language',action='store_true',help='Opt into PCLANG1 on volume changes')
    p.add_argument('--description',default='',help='Optional menu column, at most 11 ASCII characters')
    layout = p.add_mutually_exclusive_group(required=True)
    layout.add_argument('--volume',nargs=3,type=lambda x:int(x,0),metavar=('START','END','FORMAT'))
    layout.add_argument('--no-volume',action='store_true')
    a = p.parse_args()
    if a.output.exists(): p.error('Choose an unused output path')
    try:
        packaged = declare(a.source.read_bytes(),a.model,a.id,a.name,a.release,*(a.volume or ()),description=a.description,boot_language=a.boot_language)
    except ValueError as e:
        p.error(str(e))
    with a.output.open('xb') as f: f.write(packaged)
