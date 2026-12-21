# XiaoZhi Phase 1 实机验证评估报告

> **已由 Gemini 取代（2026-12-21）**：本板的小智入口与运行路径已由 Gemini Agent 接替，见 [`GEMINI_AGENT_PORT_PLAN.md`](GEMINI_AGENT_PORT_PLAN.md)。`xiaozhi_*.cpp` 保留在仓库中供参考，但不再参与正常构建；设备 NVS 中的 `xz_cfg` 绑定数据未被读写或擦除。下文保留当时的事实记录，不作改写。

## 验证快照

| 项目 | 结果 |
|---|---|
| 日期 | 2026-08-20 |
| 硬件 | Waveshare ESP32-S3-Touch-LCD-1.54 |
| 串口 | COM10 |
| 固件版本 | `touch_lcd_154 v0.23.0 (draft)` |
| 编译 | `pio run -e touch_lcd_154`：通过 |
| 烧录 | `pio run -e touch_lcd_154 -t upload`：通过，写入后 hash 校验通过并硬复位 |
| WiFi | 已连接；串口显示 `wifi_status=3`，本次 IP 为 `192.168.0.109` |
| 激活/绑定 | 用户确认已完成；使用的是本板固件身份，不复用 PC 探测脚本身份 |
| 结论 | **Phase 1 握手未通过** |

本次使用本地未跟踪的 WiFi 默认配置；报告不记录密码。烧录没有改写 NVS 中已保存的绑定信息。

## XiaoZhi 结果

用户反馈屏幕最终显示：`WebSocket error: connection closed before server hello`。

90 秒串口采集到的关键片段：

```text
[xiaozhi/ws] hello timeout after 10001 ms wifi_status=3 ip=192.168.0.109
[xiaozhi/ws] server hello timeout
[xiaozhi/ws] begin host=api.tenclass.net port=443 path=/xiaozhi/v1/ wifi_status=3 ip=192.168.0.109
[xiaozhi/ws] connected, sending hello
[xiaozhi/ws] disconnected before server hello: no reason
[xiaozhi/ws] connection closed before server hello
[xiaozhi/ws] begin host=api.tenclass.net port=443 path=/xiaozhi/v1/ wifi_status=3 ip=192.168.0.109
[xiaozhi/ws] connected, sending hello
[xiaozhi/ws] disconnected before server hello: no reason
[xiaozhi/ws] connection closed before server hello
```

判定：

- WiFi 已经真正联网，不是 `WiFi not connected` 分支。
- 至少两次 WebSocket 已完成连接并发送客户端 hello，但没有收到服务端 hello，随后连接被关闭。
- 另有一次客户端等待 server hello 达到 `10001 ms` 后超时。
- 没有收到服务端 hello，因此没有 `session_id`，也没有可记录的服务端 `sample_rate`。
- 已确认不是“连接保持约 60 秒后才断开”：本次实际观察到的是 server hello 前主动断开；同时存在一次 10 秒客户端 hello 超时。
- 断开原因由库回调返回为空，串口为 `no reason`；**原因未查，不编写未经证实的认证、身份或协议结论**。

## 第二轮：断开 Cardputer 后的隔离诊断

本轮使用 WebSockets 2.7.3 的库级诊断固件，Cardputer 未连接。串口没有出现任何 `ECP notify payload ... over limit`，但仍复现了服务端关闭。

关键证据（已省略 Authorization 等敏感头）：

```text
[xiaozhi/ws] begin host=api.tenclass.net port=443 path=/xiaozhi/v1/ wifi_status=3 ip=192.168.0.109 free_heap=188416
[WS-Client] connected to api.tenclass.net:443.
[WS-Client][handleHeader] RX: HTTP/1.1 101 Switching Protocols
[WS-Client][handleHeader] Websocket connection init done.
[xiaozhi/ws] connected, sending hello
[xiaozhi/ws] hello payload bytes=162 serialized=162 free_heap_before=141800 free_heap_after=140568
[WS][0][handleWebsocket] get ask for close. Code: 1000
[xiaozhi/ws] disconnected before server hello: no reason
[xiaozhi/ws] connection closed before server hello
```

本轮进一步判定：

- TLS 连接和 WebSocket Upgrade 均成功，服务端明确返回 `HTTP 101`；这次不是模式 B。
- hello JSON 实际序列化为 162 字节，发送帧成功；没有出现序列化失败或发送失败。
- hello 前后仍有约 141 KB / 140 KB 空闲堆，不支持“堆不足导致本次失败”的解释。
- 服务端发来 WebSocket Close 帧，close code 为 `1000`，无 reason；应用层的 `no reason` 是库回调没有继续传递 close code/reason，不等于没有收到 Close 帧。
- 在无 Cardputer 的条件下仍发生该行为，BLE 射频共存干扰目前被降级为“未证实/不是本轮首要解释”。
- 当前最可靠的现象描述是：服务端接受 Upgrade，收到固件 hello 后立即以 code 1000 关闭；**具体原因未查**。不据此编造认证、身份或协议结论。

本轮曾使用库级 debug 输出辅助取证；该输出可能包含完整 HTTP 请求头，因此后续已将板子恢复为普通诊断固件，报告不保存任何 Authorization 值。

## 第三轮：清除本板 NVS 身份后的新身份验证

烧录带有 XiaoZhi 页面临时 ENTER 重置动作的普通诊断固件后，按 ENTER 执行了 `xz::clear_all()`。该无确认诊断入口在代码审核时已移除，不随正常固件保留。串口证据如下（设备标识已脱敏，token 只记录分类和长度，不记录原文）：

```text
[xiaozhi/activation] OTA identity device_id=<redacted> client_id=<redacted-new-id>
[xiaozhi/activation] binding code: <redacted-code>
[xiaozhi/activation] OTA identity device_id=<redacted> client_id=<redacted-new-id>
[xiaozhi/activation] activated ws_url=wss://api.tenclass.net/xiaozhi/v1/ token_len=10 token_kind=test-token
[xiaozhi/ws] begin host=api.tenclass.net port=443 path=/xiaozhi/v1/ wifi_status=3 ip=192.168.0.109 free_heap=186288
[xiaozhi/ws] hello timeout after 10001 ms wifi_status=3 ip=192.168.0.109
[xiaozhi/ws] server hello timeout
```

判定：

- `client_id` 已从旧值更换为新值，证明 ENTER 清理确实生效，失败不是简单复用旧 NVS 身份。
- 新身份重新拿到了绑定码，随后 OTA 又返回 `activated`；这两个阶段均有串口证据，不能将中间状态省略。
- 新身份最终仍得到 `token_kind=test-token`、长度 10。它证明“换新 client id 后仍返回同类 test token”，但单凭这一点不能断言服务端共享测试池就是 WebSocket 关闭的根因。
- 本轮最终 WebSocket 复现模式 B：未出现 `connected, sending hello`，等待 `10001 ms` 后超时；因此本轮没有新的 close code 或 `sample_rate`。
- 清理 NVS 后出现大量 `ws_url/ws_token/client_id NOT_FOUND` 日志，这是读取已被主动删除的键造成的噪声，不等同于崩溃；具体日志降噪问题记录为未修复项。

## 开机自检与其他日志

本次烧录命令本身成功，但随后打开串口未重新捕获到完整开机自检头；因此不把旧日志冒充为本次烧录证据。此前同一固件基线已知为 `10 PASS / 4 WARN / 0 FAIL`，但本报告将本次开机自检标记为“未重新捕获”。

串口反复出现：

```text
[W][ECP] notify payload 286/287 B over limit 256 (mtu 259); listeners see truncated
```

该警告属于 BLE 状态通知载荷超限；本次没有证据证明它导致 XiaoZhi WebSocket 在 server hello 前断开，故不作因果判断。

## 尚未完成的项目

- 未获得成功握手，故未验证服务端 `sample_rate` 实测值。
- 未完成绑定码画面中长按 KEY 返回 Home 的安全性验证。
- 未完成 Connecting 状态中长按 KEY 返回 Home 的安全性验证。
- 未完成返回 Home 后进入 Settings / Dashboard / Gravity Ball Demo 的回归确认。
- 可选的 WiFi 未连接场景未测试。

## 取证当时的工作区状态

取证操作本身没有继续修改固件源代码；使用的是当时工作区中已包含诊断输出的固件。报告和 `CHANGELOG.md` 当时先保留在工作区，待后续代码审核后再纳入版本控制。WiFi 凭据文件始终只保留在本地。
