# 双人直连与输入同步

[Badminton 联机操作](../Projects/Badminton/README.md#双人联机单打) · [引擎网络模块](../Source/Runtime/Network) · [对战接入](../Source/Projects/Badminton/OnlineMatch.hpp)

房主监听一个 IPv4 TCP 端口，另一名玩家直接连接。双方都运行游戏模拟，房主在输入序列中排第一。建立连接后无需独立服务器。适用于同版本、低延迟、互相信任的玩家。传输层没有加密、身份认证、反作弊、自动穿透或中继。公网环境需要自行解决网络可达性与信任问题。

## 在引擎中接入

| 类型 | 用途 |
| --- | --- |
| [Peer](../Source/Runtime/Network/Peer.hpp) | 单线程非阻塞 TCP 收发，适合自定义消息和游戏协议 |
| [Lockstep&lt;N&gt;](../Source/Runtime/Network/Lockstep.hpp) | 在 Peer 上交换双方每个模拟步的 N 字节输入，检查兼容性、顺序和状态摘要 |
| [localIPv4Addresses](../Source/Runtime/Network/LocalAddresses.hpp) | 创建比赛时枚举本机可用网卡，便于玩家选择同一网络中的地址 |

自定义协议可直接使用 `Peer`。一方调用 `listen(port)`，另一方调用 `connect(address,port)`。返回成功表示已启动操作。每帧调用 `poll()`，通过 `state()` 判断进度，连接后用 `send()` 和 `receive()` 传送消息。每条消息由两字节大端长度和 1 到 16384 字节载荷组成。正常断线时仍可取出已经完整到达的消息。销毁对象或调用 `close()` 会释放连接。

需要相同输入驱动同一套固定步长玩法时，直接创建 `engine::net::Lockstep<N>`。每场连接使用一个新对象，初始化时提供本机角色、房主 IPv4、端口、游戏及协议版本号、资源校验值。每帧执行以下流程。

1. 调用 `poll()`。检查 `failure()`，出错则退出或提示重连。等待 `ready()` 后再提交输入。失焦时也要继续轮询并提交中性输入。
2. 用游戏时钟计算应提交的步数，最多提交 `capacity()` 个。用 `submit(batch)` 一次发送本帧的多个输入。只在首步编码按键边沿、鼠标位移和滚轮增量，后续步保留持续输入。未提交前保留边沿。
3. 即使本帧没有新输入，也要调用 `advance(step,digest)`。每凑齐一对输入，框架调用一次 `step(host,guest)`。游戏应先校验双方输入，数据无效时返回 false。返回的实际模拟步数可用于动画、镜头和音效。
4. `digest()` 每 120 个模拟步返回一次 32 位游戏状态摘要。以固定顺序读取公共模拟状态，排除视角、设备、指针和结构体填充。模拟分歧会结束连接。更改输入格式或玩法规则时应递增游戏版本号。

每侧最多领先 24 步。TCP 会等待丢失的数据重传，缺少任意一方输入时模拟也会等待。建立连接和已连接后的数据等待分别有 10 秒超时。等待玩家加入的房间可以一直保持监听。当前实现没有回滚预测或中途恢复，跨设备的浮点计算差异仍可能造成分歧。

## Badminton 示例

[CourtInput](../Source/Projects/Badminton/OnlineMatch.hpp) 把方向、备拍、球种、步法、聚焦、精确瞄准、辅助和再来一局编码成 16 字节。两端使用同一份定点解码结果。建连时核对版本及近场球员的动画触球参数。渲染和调试选项留在本机。

[Duel](../Source/Projects/Badminton/Duel.hpp) 使用两个近场视角，双方共用相同的击球判定和体力规则。每个 120 Hz 模拟步先更新两人的动作。发球阶段由发球方计算，飞行阶段由接球方推进球并判定回击或得分。对面看到的球和球员坐标绕竖轴旋转 180°。这样每步只判定一次球路，聚焦减速和下一次发球权同时反映到两端。

[MatchScene](../Source/Projects/Badminton/BadmintonProject.cpp) 在联机期间保留原来的离线比赛。退出、断线或停止编辑器 Play 时销毁连接。重新加入会启动新比赛。

## 验证

从仓库根目录执行测试。两套测试均可使用本机回环，无需 GPU。

```powershell
.\Tests\Network\run-peer-tests.ps1
.\Tests\Gameplay\run-badminton-tests.ps1
```

手动联调时启动两个实例。房主按 F10、H，另一方按 F10、输入 `127.0.0.1`、按 Enter。确认房主按 J 发长球后对面可以回击，双方比分次序相反。按 F10 离开，另一端应看到断线提示。跨机测试时改用等待页中两台电脑均能访问的 IPv4 地址。
