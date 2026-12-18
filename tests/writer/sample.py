"""Generate a small orange PNG for the Writer tests."""
import struct, sys, zlib
def chunk(t,data):
    return struct.pack('>I',len(data))+t+data+struct.pack('>I',zlib.crc32(t+data))
with open(sys.argv[1],'wb') as f:
    f.write(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',160,90,8,2,0,0,0))+
            chunk(b'IDAT',zlib.compress((b'\0'+b'\xf7\x51\x04'*160)*90))+chunk(b'IEND',b''))
