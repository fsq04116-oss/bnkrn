#!/bin/bash
# BNKRN 模块构建（WSL2 / 任意 Linux）—— 与仓库 CI 等价的手工路径
#
# 前置（一次性）:
#   wsl --import Ubuntu2204 D:\wsl\Ubuntu2204 ubuntu-base-22.04.5-base-amd64.tar.gz
#   apt-get install -y clang-19 lld-19 llvm-19 make bc bison flex libssl-dev \
#                      libelf-dev cpio gcc g++ python3 binutils-aarch64-linux-gnu \
#                      kmod zstd dwarves
#   # 内核源码: https://android.googlesource.com/kernel/common/+archive/refs/heads/android14-6.1.tar.gz
#   # 设备 config: adb pull /proc/config.gz → gunzip → device.config
#
# 用法:
#   bash tools/build_wsl.sh <kernel-src> <device.config> [module-src-dir]
#
# 关键点（踩过的坑，别改）:
#   1. 必须保留 CONFIG_DEBUG_INFO_BTF / CONFIG_DEBUG_INFO_BTF_MODULES。
#      它们给 struct module 加字段；关掉会让 .gnu.linkonce.this_module 从
#      0x440 缩到 0x400，内核按 0x440 解释 -> insmod 直接 panic 重启。
#   2. 必须用 `make modpost` 产出 vmlinux.symvers 并拷成 Module.symvers，
#      否则 __versions 没有 CRC 表。
#   3. 编完跑 tools/zero_versions.py：设备内核 CRC 与本树不同，零 CRC 让
#      check_version 跳过比对（内核里 crc==0 视为通配）。
#   4. vermagic 由 loader 运行期改成设备 kernel release；本树 LOCALVERSION
#      只补 "-androidNN-..." 后缀，第一段版本号交给 loader。
set -e

SRC="${1:?kernel source dir}"
CFG="${2:?device config file}"
MOD="${3:-}"

cd "$SRC"
cp "$CFG" .config

./scripts/config \
  --enable CONFIG_KPROBES --enable CONFIG_KRETPROBES \
  --enable CONFIG_PERF_EVENTS --enable CONFIG_HW_BREAKPOINT \
  --enable CONFIG_MISC_DEVICES \
  --enable CONFIG_DEBUG_INFO_BTF --enable CONFIG_DEBUG_INFO_BTF_MODULES \
  --disable CONFIG_AUTOFDO_CLANG \
  --disable CONFIG_HEADERS_INSTALL --disable CONFIG_GENDWARFKSYMS \
  --disable CONFIG_MEM_ALLOC_PROFILING --disable CONFIG_WERROR \
  --disable CONFIG_TRIM_UNUSED_KSYMS \
  --set-str CONFIG_UNUSED_KSYMS_WHITELIST "" \
  --disable CONFIG_MODULE_SIG_ALL --disable CONFIG_MODULE_SIG_FORCE \
  --disable CONFIG_CFI_PERMISSIVE \
  --disable CONFIG_LOCALVERSION_AUTO \
  2>/dev/null || true

# 设备 release 去掉版本号只剩后缀: 6.1.138-android14-11-gxxx -> -android14-11-gxxx
REL=$(head -1 "$SRC/.config" 2>/dev/null; true)
LV=$(grep -o 'CONFIG_LOCALVERSION="[^"]*"' "$CFG" | head -1 | cut -d'"' -f2)
if [ -z "$LV" ]; then
  # 从 /proc/version 的 release 推：取第一个 '-' 之后的全部
  echo "[!] 设备 config 里没有 LOCALVERSION, 请手工 --set-str CONFIG_LOCALVERSION \"-androidNN-...\""
fi
[ -n "$LV" ] && ./scripts/config --set-str CONFIG_LOCALVERSION "$LV"

export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
M="make LLVM=-19"

$M olddefconfig
grep -E "^CONFIG_(CFI_CLANG|LTO_NONE|LOCALVERSION|DEBUG_INFO_BTF_MODULES)=" .config

$M -j"$(nproc)" modules_prepare
$M -j"$(nproc)" modpost
cp vmlinux.symvers Module.symvers
echo "symvers: $(wc -l < Module.symvers) 行"

if [ -n "$MOD" ]; then
  rm -rf drivers/bnkrn && mkdir -p drivers/bnkrn
  cp -r "$MOD"/. drivers/bnkrn/
  rm -f drivers/bnkrn/*.bak-*
  $M M=drivers/bnkrn -j"$(nproc)" modules
  cd drivers/bnkrn
  # struct module 尺寸必须和厂商 ko 一致, 否则内核越界 -> panic
  readelf -SW bnkrn.ko | grep this_module
  python3 "$(dirname "$0")/zero_versions.py" bnkrn.ko -o bnkrn-z.ko
  llvm-strip-19 --strip-debug bnkrn-z.ko
  modinfo bnkrn-z.ko | grep -E "^(name|version|vermagic)"
  echo "== 产物: $SRC/drivers/bnkrn/bnkrn-z.ko =="
fi
