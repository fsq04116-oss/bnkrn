#!/bin/bash
# 部署 bnkrn 服务端 v2 + 初始化版本表
set -e
systemctl restart bnkrn
sleep 2
systemctl is-active bnkrn
journalctl -u bnkrn -n 5 --no-pager | tail -3 || true

sha=$(sha256sum /srv/bnkrn/dl/BNKRN-load-net | cut -d' ' -f1)
sz=$(stat -c%s /srv/bnkrn/dl/BNKRN-load-net)
note='首个服务器版加载器：X25519 封箱 / 设备绑定 / memfd+finit_module / 明文不落盘'

if [ "$(sqlite3 /srv/bnkrn/data.db 'select count(*) from versions;')" = "0" ]; then
  sqlite3 /srv/bnkrn/data.db "INSERT INTO versions(ver,notes,file,sha256,size,created,latest)
    VALUES('2.0.0','$note','BNKRN-load-net','$sha',$sz,strftime('%s','now'),1);"
fi

echo "--- versions ---"
sqlite3 -header -column /srv/bnkrn/data.db "select id,ver,size,latest from versions;"
echo "--- devices ---"
sqlite3 -header -column /srv/bnkrn/data.db "select id,model,os,kver,last_seen from devices order by id desc limit 5;"
echo "--- payloads ---"
ls -l /srv/bnkrn/payloads | tail -8
echo "--- dl ---"
ls -l /srv/bnkrn/dl
