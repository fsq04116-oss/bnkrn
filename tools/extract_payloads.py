#!/usr/bin/env python3
"""从旧 bnkrn loader ELF 里把内嵌的 ko 载荷全部抽出来。

旧 loader 是 PIE，`bnkrn_payloads[]` 里的指针在文件里是 0，真值在
`.rela.dyn` 的 addend 里（R_AARCH64_RELATIVE）。所以必须:
  1. 解析 ELF64 段表 + 节表
  2. 读 .rela.dyn 建 vaddr -> value 映射
  3. 按 payload.h 的布局找 40 字节记录:
       +0  const char *kver      (重定位)
       +8  const char *vermagic  (重定位)
       +16 unsigned int size
       +20 uint8_t nonce[12]
       +32 const char *b64       (重定位)
  4. base64 → chacha20 解密 → 校验 ELF magic

用法:
    python tools/extract_payloads.py <loader> -o dist
"""
import argparse
import base64
import os
import re
import struct
import sys

KEY = bytes([
    0x9e, 0x37, 0x79, 0xb9, 0x7f, 0x4a, 0x7c, 0x15,
    0xc3, 0x27, 0x8f, 0xd4, 0x62, 0xa1, 0x0b, 0xe6,
    0x11, 0xcd, 0x54, 0x3a, 0xf8, 0x70, 0x92, 0x1d,
    0x8b, 0x4e, 0x26, 0xd9, 0x35, 0x6f, 0xa8, 0x03,
])
R_AARCH64_RELATIVE = 1027


def _rotl(v, c):
    return ((v << c) | (v >> (32 - c))) & 0xFFFFFFFF


def _qr(x, a, b, c, d):
    x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] ^= x[a]; x[d] = _rotl(x[d], 16)
    x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] ^= x[c]; x[b] = _rotl(x[b], 12)
    x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] ^= x[a]; x[d] = _rotl(x[d], 8)
    x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] ^= x[c]; x[b] = _rotl(x[b], 7)


def _block(key, nonce, counter):
    st = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574]
    st += list(struct.unpack('<8I', key))
    st += [counter]
    st += list(struct.unpack('<3I', nonce))
    x = list(st)
    for _ in range(10):
        _qr(x, 0, 4, 8, 12); _qr(x, 1, 5, 9, 13)
        _qr(x, 2, 6, 10, 14); _qr(x, 3, 7, 11, 15)
        _qr(x, 0, 5, 10, 15); _qr(x, 1, 6, 11, 12)
        _qr(x, 2, 7, 8, 13); _qr(x, 3, 4, 9, 14)
    return struct.pack('<16I', *[(x[i] + st[i]) & 0xFFFFFFFF for i in range(16)])


def chacha20_xor(data, key, nonce):
    out = bytearray(data)
    off, ctr = 0, 1
    while off < len(out):
        ks = _block(key, nonce, ctr)
        ctr += 1
        n = min(64, len(out) - off)
        for i in range(n):
            out[off + i] ^= ks[i]
        off += n
    return bytes(out)


class Elf:
    def __init__(self, blob):
        if blob[:4] != b'\x7fELF' or blob[4] != 2:
            raise SystemExit('不是 ELF64')
        self.blob = blob
        e_phoff = struct.unpack_from('<Q', blob, 0x20)[0]
        e_phentsize, e_phnum = struct.unpack_from('<HH', blob, 0x36)
        e_shoff = struct.unpack_from('<Q', blob, 0x28)[0]
        e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', blob, 0x3A)

        self.segs = []
        for i in range(e_phnum):
            off = e_phoff + i * e_phentsize
            p_type = struct.unpack_from('<I', blob, off)[0]
            p_offset, p_vaddr = struct.unpack_from('<QQ', blob, off + 8)
            p_filesz = struct.unpack_from('<Q', blob, off + 32)[0]
            if p_type == 1 and p_filesz:
                self.segs.append((p_vaddr, p_vaddr + p_filesz, p_offset))

        self.sections = []
        for i in range(e_shnum):
            off = e_shoff + i * e_shentsize
            sh_name, sh_type = struct.unpack_from('<II', blob, off)
            sh_offset, sh_size = struct.unpack_from('<QQ', blob, off + 24)
            sh_addr = struct.unpack_from('<Q', blob, off + 16)[0]
            self.sections.append(dict(name_off=sh_name, type=sh_type,
                                      offset=sh_offset, size=sh_size,
                                      addr=sh_addr))
        shstr = self.sections[e_shstrndx]
        base = shstr['offset']
        end = base + shstr['size']
        for s in self.sections:
            o = base + s['name_off']
            z = blob.find(b'\x00', o, end)
            s['name'] = blob[o:z if z > 0 else end].decode('utf-8', 'replace')

    def section(self, name):
        for s in self.sections:
            if s['name'] == name:
                return s
        return None

    def read(self, vaddr, size):
        for start, end, off in self.segs:
            if start <= vaddr and vaddr + size <= end:
                o = off + (vaddr - start)
                return self.blob[o:o + size]
        return None

    def cstr(self, vaddr, limit=4096):
        for start, end, off in self.segs:
            if start <= vaddr < end:
                o = off + (vaddr - start)
                raw = self.blob[o:min(o + limit, off + (end - start))]
                z = raw.find(b'\x00')
                return raw[:z] if z >= 0 else raw
        return None

    def valid(self, vaddr):
        return vaddr and any(s <= vaddr < e for s, e, _ in self.segs)

    def relocations(self):
        """vaddr -> 重定位后的值 (只取 R_AARCH64_RELATIVE)"""
        out = {}
        for s in self.sections:
            if s['type'] != 4:          # SHT_RELA
                continue
            blob = self.blob
            o, n = s['offset'], s['size'] // 24
            for i in range(n):
                base = o + i * 24
                r_offset, r_info = struct.unpack_from('<QQ', blob, base)
                r_addend = struct.unpack_from('<q', blob, base + 16)[0]
                if (r_info & 0xFFFFFFFF) == R_AARCH64_RELATIVE:
                    out[r_offset] = r_addend & 0xFFFFFFFFFFFFFFFF
        return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('loader')
    ap.add_argument('-o', '--out', default='dist')
    args = ap.parse_args()

    blob = open(args.loader, 'rb').read()
    elf = Elf(blob)
    reloc = elf.relocations()
    print('[i] PT_LOAD=%d 节=%d 重定位=%d' % (len(elf.segs), len(elf.sections), len(reloc)))

    def ptr(vaddr):
        """读一个指针字段: 文件里可能是 0, 真值在重定位表"""
        v = reloc.get(vaddr)
        if v is not None:
            return v
        raw = elf.read(vaddr, 8)
        return struct.unpack('<Q', raw)[0] if raw else 0

    def file_off(vaddr):
        for s, e, o in elf.segs:
            if s <= vaddr < e:
                return o + (vaddr - s)
        return None

    kver_re = re.compile(rb'^\d+\.\d+(\.\d+)?$')
    found = {}
    os.makedirs(args.out, exist_ok=True)

    for s, e, o in elf.segs:
        for off in range(o, o + (e - s) - 40, 8):
            kver_v = off - o + s
            kp = ptr(kver_v)
            vp = ptr(kver_v + 8)
            if not (elf.valid(kp) and elf.valid(vp)):
                continue
            kver = elf.cstr(kp, 32)
            if not kver or not kver_re.match(kver):
                continue
            size = struct.unpack_from('<I', blob, off + 16)[0]
            if not (0 < size < 32 * 1024 * 1024):
                continue
            nonce = blob[off + 20:off + 32]
            bp = ptr(kver_v + 32)
            if not elf.valid(bp):
                continue
            b64 = elf.cstr(bp, 64 * 1024 * 1024)
            if not b64 or len(b64) < 256:
                continue
            try:
                cipher = base64.b64decode(b64, validate=False)
            except Exception:
                continue
            if len(cipher) != size:
                continue
            plain = chacha20_xor(cipher, KEY, nonce)
            if plain[:4] != b'\x7fELF':
                continue
            k = kver.decode()
            if k in found:
                continue
            name = 'bnkrn-%s.ko' % k
            with open(os.path.join(args.out, name), 'wb') as f:
                f.write(plain)
            vm = (elf.cstr(vp, 256) or b'').decode('utf-8', 'replace')
            found[k] = len(plain)
            print('[OK] %-20s %9d 字节  %s' % (name, len(plain), vm))

    if not found:
        print('[x] 一个都没抽到', file=sys.stderr)
        return 1
    print('[OK] 共 %d 个: %s' % (len(found), ', '.join(sorted(found))))
    return 0


if __name__ == '__main__':
    sys.exit(main())
