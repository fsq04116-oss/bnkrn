/* payload_empty.c — 纯服务器版刷入器用: 内嵌载荷表为空
 *
 * 这样编出来的 ELF 里一个 ko 字节都没有 —— 静态分析拿不到任何模块内容,
 * 载荷只在运行时由授权服务器 X25519 封箱下发。
 */
#include <stdint.h>

#include "payload.h"

const struct bnkrn_payload bnkrn_payloads[] = {
	{ 0, 0, 0, { 0 }, { 0 }, { 0 }, 0, 0 }
};

const int bnkrn_payload_cnt = 0;
