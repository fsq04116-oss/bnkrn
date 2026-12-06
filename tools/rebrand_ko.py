#!/usr/bin/env python3
"""把已编译 ko 的模块名从 bnkrn 改成 BNKRN, 并可顺带改版本号。

为什么要在二进制上改而不是重编:
    `struct module.name` 是 ko 里 `.gnu.linkonce.this_module` 段内一个
    56 字节的 char 数组, 名字只是数组里的字符串。CI 重编当然更干净,
    但当前环境没有内核树, 先做等长内联改写: 找到段内唯一的 "bnkrn\\0",
    写成 "bnkrn\\0" —— 目标数组远大于 6 字节, 不会越界、不会移动任何数据。

版本号 (--version):
    `.modinfo` 是一串 NUL 分隔的字符串, 条目顺序无所谓。这里原地重排:
    先写除 version 之外的所有条目, 最后写 "version=<新版本>", 剩余字节补 0。
    段大小/偏移不变, 后面的 parm= 条目一个不丢; 内核扫描到全 0 就停,
    正好在读完全部有效条目之后。loader 里的 fix_vermagic 也按同样规则扫,
    不受影响。

幂等: 已经是 bnkrn / 版本已经是目标值的直接跳过 (CI 重编出来的 ko 用得上)。

用法:
    python tools/rebrand_ko.py dist/bnkrn-6.1.155.ko -o dist/bnkrn --version v1
"""
import argparse
import os
import struct
import sys

NAME_SEC = '.gnu.linkonce.this_module'
OLD = b'bnkrn\x00'
NEW = b'bnkrn\x00'


def sections(blob):
    e_shoff = struct.unpack_from('<Q', blob, 0x28)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', blob, 0x3A)
    shstr_off = struct.unpack_from('<Q', blob, e_shoff + e_shstrndx * e_shentsize + 0x18)[0]
    out = []
    for i in range(e_shnum):
        sh = e_shoff + i * e_shentsize
        name_off = struct.unpack_from('<I', blob, sh)[0]
        end = blob.index(b'\x00', shstr_off + name_off)
        name = blob[shstr_off + name_off:end].decode('utf-8', 'replace')
        off = struct.unpack_from('<Q', blob, sh + 0x18)[0]
        size = struct.unpack_from('<Q', blob, sh + 0x20)[0]
        out.append((name, off, size))
    return out


def patch_version(blob, version):
    """原地重写 .modinfo, 返回 (状态, 旧版本)"""
    for name, off, size in sections(blob):
        if name != '.modinfo':
            continue
        seg = bytes(blob[off:off + size])
        entries = []
        old = None
        pos = 0
        while pos < len(seg):
            end = seg.find(b'\x00', pos)
            if end < 0:
                break
            e = seg[pos:end]
            if not e:
                break
            pos = end + 1
            if e.startswith(b'version='):
                old = e[len(b'version='):].decode('utf-8', 'replace')
                continue                     # 最后再写
            entries.append(e)

        new_ver = b'version=' + version.encode('utf-8')
        if old == version:
            return 'skip', old
        entries.append(new_ver)

        body = b''.join(e + b'\x00' for e in entries)
        if len(body) > size:
            return 'nofit', old
        blob[off:off + len(body)] = body
        blob[off + len(body):off + size] = b'\x00' * (size - len(body))
        return 'ok', old
    return 'no-section', None


def patch(path, out_path, version=None):
    blob = bytearray(open(path, 'rb').read())
    if blob[:4] != b'\x7fELF' or blob[4] != 2:
        return 'not-elf', 0, None

    state = 'already'
    name_off = 0
    for name, off, size in sections(blob):
        if name != NAME_SEC:
            continue
        seg = blob[off:off + size]
        if NEW in seg and OLD not in seg:
            break
        idx = seg.find(OLD)
        if idx < 0:
            state = 'no-name'
            break
        if seg.find(OLD, idx + 1) >= 0:
            state = 'ambiguous'
            break
        blob[off + idx:off + idx + len(NEW)] = NEW
        name_off = idx
        state = 'patched'
        break
    else:
        state = 'no-section'

    vstate, old_ver = ('skip', None)
    if version:
        vstate, old_ver = patch_version(blob, version)

    open(out_path, 'wb').write(blob)
    return state, name_off, (vstate, old_ver)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ko', nargs='+')
    ap.add_argument('-o', '--outdir', default='dist/bnkrn')
    ap.add_argument('--version', default=None, help='同时改 .modinfo 里的 version= (如 v1)')
    args = ap.parse_args()

    os.makedirs(args.outdir, exist_ok=True)
    bad = 0
    for p in args.ko:
        base = os.path.basename(p)
        out = os.path.join(args.outdir, base.replace('bnkrn-', 'bnkrn-'))
        try:
            st, off, vinfo = patch(p, out, args.version)
        except Exception as e:                       # noqa: BLE001
            print('[x] %-22s %s' % (base, e))
            bad += 1
            continue
        tag = {'patched': 'OK  ', 'already': 'SKIP', 'no-section': 'ERR ',
               'no-name': 'ERR ', 'ambiguous': 'ERR ', 'not-elf': 'ERR '}[st]
        vtxt = ''
        if args.version:
            vst, old = vinfo
            vtxt = '  version %s -> %s' % (old or '?', args.version) if vst == 'ok' else \
                   ('  version 已是 %s' % args.version if vst == 'skip' else
                    '  version 改不了 (%s)' % vst)
        print('[%s] %-22s -> %-22s name@sec+%d%s' % (tag, base, os.path.basename(out), off, vtxt))
        if tag == 'ERR ':
            bad += 1
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
