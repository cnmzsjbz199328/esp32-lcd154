# 独立 agent 启动提示词

把下面内容发给独立 agent，工作目录设为 `esp32-lcd154`。这是新任务交接，
不需要恢复原 Claude 会话，也不要删除旧 TAKEOVER.lock 让旧 agent 自动恢复。

```text
请按 docs/RADIO_EXPANSION_PLAN.md 实施 Radio 电台扩展的主任务 A0～A4。
目标：设备通过 Worker 获取精选目录，首次固件升级后增减精选台无需再次烧录。
先做约 12～15 个经实测的精选项，以能通过验证的数量为准；不做可选 B/Radio Browser 搜索、
收藏/最近/更多分类/中文字体/AAC/HLS/频谱，不为凑数量发布未验证台。

两个授权工作区：
1. C:\Users\tj169\Flinders\work\Learning\esp32-lcd154：本板固件。
2. C:\Users\tj169\Flinders\work\Learning\esp32-system-embedded：仅 server/、
   Radio 相关 scripts 测试和必要服务器文档允许修改。这是对固件 CLAUDE.md 中
   “兄弟仓库只读”的限定例外；兄弟仓库板级固件/Pet 等其他功能及另外两个参考仓库仍只读。

先读双方规则、上述计划、P1 最新进度、GEMINI_AGENT_PORT_PLAN.md §11 和板卡 CHANGELOG。
计划中记录的 HEAD/status 是交接观察值；若有新变化，检查来源并保护，不能要求工作区干净，
不能 reset/clean/覆盖既有改动。固件当前包含未提交 P0/P1，Worker 的 index.js 也已有修改。
为本任务建立独立所有权记录，确认无其它 agent 同时编辑、构建或占用 COM10。
旧 handoff-radio-p0p1/TAKEOVER.lock 保留以阻止原 agent 恢复；不要把它当成可以删除的垃圾文件。

允许在这两个限定范围内编写代码、执行离线测试并准备可审查的部署产物。
不要只重新给建议；连续完成能够独立执行的 A0～A2 和 A3 的候选调查/离线验证。
生产或预发布部署都先给出具体 diff、测试、目标和回滚方案，再取得我的明确部署批准；
部署未批准时继续完成可独立推进的设备模型、fixture、打包和交付文档，不虚报线上联调已完成。
不得推送、合并，未经要求不提交已有或本任务改动。

保留现有 6 ID 与 resolve/stream/transport=http 的兼容行为；新固件遇旧 Worker 必须退回 ROM。
目录正文最多 4096 B、每类最多 20 项、ID 最多 39 ASCII 字节、名称最多 32 ASCII 字节。
核查全部 32 B 旧 ID 缓冲，防止截断；目录/浏览/播放快照拥有数据，刷新不能改掉当前播放台。
网络和目录解析不得阻塞 UI；大 JSON/数组不得放在 RadioTask 栈上，基线余量只有 992/8192 B。
保持 TLS 校验、证书包一次安装、每流新 HTTPClient、源槽位保护、600ms 防抖和真实 PCM 状态。
不加 setInsecure，不改 DAC 0dB 上限，不改 Worker 的 AI/Music/Weather 行为。
BLE state 继续只保留精简 rc，总长度不超过 256 B。

板上 P1 镜像为 a803c93f84240a86deb762676073226c60f35c1e5e61f5a830240b49e203e70a，
备份在 C:\Users\tj169\esp32-lcd154-images\gemini-0.24.0-radio-p1-a803c93f\。
P0 的 BBC 直播解码失败、BBC 播客 0PCM 超时尚未解决；P1 实体按钮/触摸/画面仍待人工确认。
新任务不得把这些旧问题写成已修复，也不因扩目录暗中扩大为播放后端重构。

常规烧录沿用现有授权，不逐次询问；每次核对 COM10 USB 303A:1001、
MAC 28:84:85:56:ec:38、16MB、实际分区和活动 app0，只写 0x10000 并回读比对。
不读/擦 NVS、不碰 COM19、不跑默认 upload；用 pio 自带 esptool，921600。
串口脚本放会话临时目录，DTR/RTS=false。每个镜像保存到仓库外新目录并附 SHA256SUMS。
Key 只在本机/NVS，交付源码、镜像和日志前运行 check_no_keys；不输出 Key 或签名 URL。

运行计划列出的 native/Gemini、clean build、Worker fixture 和兼容测试。
不要把浏览器烟测的 SKIP 当 PASS，不自动调用真实 AI 服务或启动循环网络探测。
每个新增精选台至少播放60秒、一个HTTPS代理源5分钟、20次含HTTP↔HTTPS和<600ms输入的切台；
实测栈/堆、BLE长度以及触摸/实体按键/BLE三路操作，未测的如实列出。
核心验收：烧录一次后只更新 Worker 目录，设备能发现并播放新增台，固件BIN哈希不变。

持续维护 docs/RADIO_EXPANSION_PROGRESS.md；最终更新 CHANGELOG 和“新增一台”的维护说明。
中文报告代码/版本/镜像哈希、逐项结果、证据路径、未解决问题与部署批准等待项。
```
