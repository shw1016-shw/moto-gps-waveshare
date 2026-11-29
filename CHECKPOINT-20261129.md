# 节点隔断：2026-11-29 可还原工作点

> 在此节点，整套骑行导航系统已端到端跑通。后续开发新内容（如金华/永康离线地图包）之前，
> 用本清单可完整还原到此状态。**做任何破坏性改动前先读这份文档。**

## 一、此节点已验证可用的状态

| 环节 | 状态 | 地址 / 关键值 |
|---|---|---|
| ESP32 固件（板上当前烧录） | ✅ 已验证 BLE 导航 + 黑屏修复 | commit `e690c26`, tag `checkpoint-20261129-working` |
| iOS App | ✅ 爱思助手自签已装，锁屏后台定位未实车验证 | `MOTO-GPS-0.3.1-6-unsigned.ipa` |
| 腾讯云函数网关 | ✅ healthz 200 / 搜索 / 算路全通 | `https://1544332945-h6e54h3gou.ap-shanghai.tencentscf.com` |
| 高德 Key（Web 服务型） | ✅ 三项权限验证通过 | `8fc675361f199bf6f6f241bc309d6501` |
| 地图底图（PMTiles/R2） | ⚠️ 故意禁用（国内不可达），转向文字导航不受影响 | `MOTO_MAP_PMTILES_URL=disabled` |
| Cloudflare 网关 | ⚠️ 已部署但国内不可达，保留垃圾桶 | `moto-gps-gateway.moto-gps-693209945.workers.dev` |

## 二、固件源码 commit（还原主依据）

- 提交：`e690c26ad0ba151708d82e0db284ec3281975fb6`
- 标签：`checkpoint-20261129-working`
- 分支：`main`

包含的所有改动：
1. `platforms/esp32/main/app_main.cpp` — BLE 延迟 2 秒 + 显示自愈任务（黑屏修复）
2. `platforms/esp32/main/board_port.h` / `board_port_waveshare_1_75c.cpp` — `board_port_flush_ever_observed()`
3. `backend/deploy-scf/` — 腾讯云函数版网关（含 scf_bootstrap、compat.js、debug 错误透传）
4. `backend/cloudflare/wrangler.jsonc` — Cloudflare 版配置（amap 模式、禁用 PMTiles）
5. `tools/` — 串口调试脚本

## 三、固件二进制备份（无需重编译即可回滚）

| 文件 | 说明 | SHA256 |
|---|---|---|
| `backup/moto-gps-working-20261129.bin` | 当前工作固件 app（1.3MB） | `99de0cbc8b5ce2671af20450e775ab1e86060c5630ff693f8968edc094921250` |
| `backup/partition-table-20261129.bin` | 分区表 | — |
| `backup/bootloader-20261129.bin` | bootloader | — |
| `backup/waveshare-original-20261128.bin` | 微雪原厂 Flash 全量（33MB） | `b88ad1c2…0983` |

## 四、回滚操作步骤

### A. 回滚固件到本节点（最快，5 分钟）

```bash
cd /c/Users/PRECISION/WorkBuddy/2026-11-03-17-05-25/moto-gps
cmd //c "set MSYSTEM=&& call C:\esp\esp-idf\export.bat >nul 2>&1 && \
  cd /d C:\Users\PRECISION\WorkBuddy\2026-11-03-17-05-25\moto-gps && \
  python -m esptool --chip esp32s3 --port COM3 write_flash \
    0x0 backup/bootloader-20261129.bin \
    0x8000 backup/partition-table-20261129.bin \
    0x10000 backup/moto-gps-working-20261129.bin"
```

或从源码重编：
```bash
git checkout checkpoint-20261129-working
idf.py -C platforms/esp32 build flash -p COM3
```

### B. 回滚源码（不刷机）

```bash
git checkout checkpoint-20261129-working -- .    # 恢复文件
git reset --hard checkpoint-20261129-working     # 彻底回退（丢弃之后的提交）
```

### C. 回滚到微雪原厂固件

```bash
python -m esptool --chip esp32s3 --port COM3 write_flash 0 backup/waveshare-original-20261128.bin
```

### D. 网关回滚（腾讯云函数）

`backend/deploy-scf/` 目录已完整保留在 commit 中。重新打包 zip：
```bash
cd backend/deploy-scf && python -c "import zipfile,os; ..."  # 见工作日志
```
上传 zip 到腾讯云函数即可（环境变量：`MOTO_PROVIDER=amap`, `AMAP_WEB_SERVICE_KEY`, `MOTO_MAP_PMTILES_URL=disabled`）。

## 五、下一步开发隔离规则（重要）

从本节点之后的新功能（金华/永康离线地图包）开始：
1. **新功能一律在 git 新分支上做**：`git checkout -b feature/jinhua-map-pack`
2. 固件 bin 改动前，先把当前 bin 复制成 `backup/moto-gps-pre-<功能名>.bin`
3. 每次烧录新固件前，确认板上当前固件与本节点 bin 的 SHA256 一致（或明确知道会破坏什么）
4. 网关改动前，先下载腾讯云函数当前代码包备份
5. 本清单和 tag `checkpoint-20261129-working` **永不删除**

## 六、节点时刻的已知问题（非阻塞，留待后续）

- 地图底图禁用 → 圆屏无 2.5D 建筑/道路背景（**下一阶段要解决的正是这个**）
- iPhone 锁屏后台定位、7 天签名刷新未做真车长期验证
- 网关 debug 版错误透传代码仍在线上（联调期可用，正式发布可清理）
- Cloudflare token 7 天后失效（2026-12-05 左右）
