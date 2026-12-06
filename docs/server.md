# BNKRN 授权服务器（bnkrn.jujue.sbs）

## 1. 架构

```
[设备] BNKRN-load-net (36 KB ELF, 零 ko)
   │  ① POST /api/v1/register  {fp, kver, pub}      ← pub = X25519 公钥
   │  ② POST /api/v1/payload   {fp, kver}
   ▼                                          (明文 HTTP :80)
[服务器 103.121.93.144]
   │  验设备(拉黑/开放模式/卡密) → 选载荷(同版本线最高 patch)
   │  生成临时密钥对, shared = X25519(esk, device_pub)
   │  k_enc = SHA256("bnkrn-seal-v1" ‖ shared ‖ epk ‖ dpk)
   │  ct = ChaCha20(k_enc, nonce, ko) ; tag = HMAC(k_mac, epk‖nonce‖ct)
   ▼
[设备]  用本机私钥算同一个 shared → 验 tag → 解密 → fix_vermagic
        → memfd_create + finit_module（明文不落盘）
```

**为什么设备 API 不需要 TLS**：载荷是封箱给这台设备的，报文里只有公钥和密文，
中间人抓到也解不开；被打断的话最多是拒绝服务。后台管理页面走 HTTPS（有密码，
必须加密）。

服务器主密钥（`/srv/bnkrn/master.key`）**永远不出服务器**，它只用来……（实际上目前
未直接使用：载荷密钥就是设备自己的 shared secret，主密钥留给后续「内容密钥 +
封箱」的演进，见 §7）。

## 2. 端点

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/health` | `{"ok":true,"ver":"1.0.0","open":true}` |
| POST | `/api/v1/register` | `{fp,kver,pub}` → `{ok,dev_id,open}` |
| POST | `/api/v1/payload` | `{fp,kver}` → `{ok,kver,size,epk,nonce,tag,b64}` |
| GET | `/admin/login` | 登录页（HTTPS） |
| GET | `/admin` | 概览：设备/卡密/载荷/请求数 + 最近日志 |
| GET/POST | `/admin/cards` `/admin/cards/new` `/admin/cards/act` | 生成/启用/禁用卡密 |
| GET/POST | `/admin/devices` `/admin/devices/act` | 设备列表、拉黑/解封 |
| GET/POST | `/admin/payloads` `/admin/payloads/upload` `/admin/payloads/del` | 上传/删除各内核版本 ko |
| GET | `/admin/logs` | 请求日志（400 条） |
| GET/POST | `/admin/settings` | 开放模式、每日请求上限等 |

后台账号：`jujuenb` / `asd258258`（PBKDF2-SHA256 120k 轮存库）

## 3. 服务器上有什么

```
/srv/bnkrn/
├── app.py              # 单文件服务（Python 标准库，无第三方依赖）
├── data.db             # SQLite: admin/cards/devices/payloads/logs/settings
├── master.key          # 32 字节，0600，不出机器
├── session.key         # 后台会话签名密钥，0600
└── payloads/           # 7 个 ko，0600
    ├── 5.10.198.ko  5.15.149.ko  6.1.155.ko  6.1.182.ko
    └── 6.6.66.ko    6.12.58.ko   6.18.21.ko
```

- systemd：`bnkrn.service`（127.0.0.1:8088，`ProtectSystem=strict`）
- nginx：80 → `/api/*` 直连；`/admin` 301 到 443；443 → 全站代理 + Let's Encrypt
- ufw：只开 22/80/443

## 4. 常用运维

```bash
systemctl status bnkrn            # 服务状态
journalctl -u bnkrn -n 50         # 服务日志
sqlite3 /srv/bnkrn/data.db "select * from devices order by id desc limit 10;"
sqlite3 /srv/bnkrn/data.db "update settings set v='0' where k='open_mode';"  # 关掉开放模式
certbot renew --dry-run           # 证书续期演练（已配自动续期）
```

## 5. 开放模式 vs 卡密模式

- `open_mode=1`（默认）：**任何设备只要注册就给载荷**，适合「公益、用户多」。
  防滥用靠：每 IP 60 次/分钟限速、设备请求计数、随时拉黑单个设备。
- `open_mode=0`：必须绑卡密。卡密在后台生成（`BN-XXXXXXXX`），带天数与设备上限。

切换不用重启：改 `settings` 表立刻生效。

## 6. 设备端

```bash
# 服务器版（推荐, ELF 里没有 ko）
./BNKRN-load-net
./BNKRN-load-net --server 127.0.0.1:8088     # 指向别的服务器调试

# 离线版（内嵌 7 个 ko, 断网可用）
./BNKRN-load-offline

# 设备身份
/data/local/tmp/.bnkrn_id     # 32 字节私钥, 首次运行生成, 0600
```

失败路径：
- `载荷不可用 rc=-6` → 封箱认证失败（设备密钥被换过 / 服务器不是正版）
- `没有 6.x 的载荷` → 服务器 `payloads/` 里缺这条版本线
- `license required` → `open_mode=0` 且该设备没绑卡密

## 7. 还能再往上加

| 层 | 做法 |
|---|---|
| 内容密钥 + 封箱 | 服务器用 master.key 派生**全局内容密钥**，先用它加密 ko，再把它封箱给设备。这样即使某台设备被完全逆向，泄露的也只是那一台能解的载荷 |
| 每设备水印 | 分发时把 `distributor=<id>` 写进 `.modinfo` 再加密，泄露可溯源 |
| 请求签名 | 设备用私钥对 `{fp,kver,time}` 签名，服务器验签，防重放/伪造注册 |
| 反调试 | loader 里查 `TracerPid`、frida 端口、`/proc/self/maps` |
| 商业壳 | 拿 `BNKRN-load-net`（36 KB）去喂 Virbox / 自研壳做二次保护 |

---

## 附录：v2 服务端能力（2026-11-30 上线）

- **设备型号统计**：加载器注册时上报 `ro.product.brand/model`、`ro.build.version.release/sdk`、
  `ro.product.cpu.abi`，后台概览显示 TOP10 型号、内核分布、Android 版本分布。
- **累计 / 在线**：累计设备、当前在线（`last_seen` 在 `online_window` 内，默认 300 秒）、
  今日新增、7 日活跃、今日下发、累计下发。设备列表带绿点在线标记。
- **版本更新**：`/admin/versions` 上传加载器 → 自动 sha256 + 大小 → 设为最新；
  `/download` 直接下载，`/api/v1/version` 返回最新版本，`/changelog` 公开更新记录；
  **加载器启动时会比对版本号并提示更新**。
- **产品验证**：`/verify` 支持卡密（`BN-XXXXXXXX`）或设备序列号/型号查询，
  对应接口 `POST /api/v1/verify`。
- **产品介绍**：`/` 展示产品定位、能力标签、公开运行数据（累计/在线/今日/7日/下发/版本）、
  支持内核矩阵、使用步骤、型号分布。