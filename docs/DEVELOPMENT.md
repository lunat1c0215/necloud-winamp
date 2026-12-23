# NECloud for Winamp — 开发记录

> 本文由开发期的 27 份记录合并而成，保留原始验证数据、命令与结论。
> 仓库不包含截图；文中提到的 `out/*.png` 是本机产物，已省略。

## 发布记录

### v1.0.1.4（2026-12-23）

- 新增账号状态检查、下载管理及本地播放联动。
- 已验证 MP3、FLAC 下载和队列恢复、校验值、封面与标签，并在 Winamp 中验证右键下载。
- 未执行完整桌面回归，包括长时间播放、跨账号切换和休眠恢复。

### v1.0.1.3（2026-12-12）

- 媒体库当前播放列表展示与当前曲目定位。
- 歌词窗口多行、逐字、滚动/双击定位及首选项配置；Modern 主题配色同步修复。
- 最近播放增加最近一周视图；改善旧版皮肤切换响应。
- 本次发版自动构建目标为两个 Winamp 插件 DLL；桌面端完整回归需另行记录。

## 目录

1. Winamp 5.6.6 GPP / IPC 契约表
2. Winamp 5.6.6.3516 逆向分析结论（窗口 / 吸附子系统）
3. 音乐平台 × Winamp 原生插件开发规范与工作步骤
4. M1 内嵌 HTTP 源验收记录
5. M2 结果：Winamp 原生媒体库节点与歌单播放
6. M3 结果：登录窗口与 DPAPI 会话
7. NECloud for Winamp — 待办清单
8. NECloud for Winamp — P0 稳定性改造
9. P1-1 缓存上限与共用淘汰
10. P1-2 直链内存缓存
11. P2-1 共用配置层
12. P2-2 原生设置对话框 + 媒体库「设置」节点
13. P2-3 Winamp 原生首选项页（2026-10-30）
14. 收藏专辑接入（2026-10-30）
15. 每日推荐接入（2026-10-30）
16. 收藏歌曲 L1（2026-10-30）
17. 「最近播放」数据源修复（2026-10-30）
18. 「我喜欢的音乐」原生搜索（2026-10-30）
19. 曲目刷新保持选中项与滚动位置（P4-3）
20. 歌单更新同步（M2 收尾）
21. 私人 FM 与流式歌单落地方案（2026-10-30）
22. 私人 FM 落地记录（2026-10-30）
23. 在线搜索 V1（2026-10-30）
24. 在线搜索 V2 设计（2026-10-30）
25. 歌单细分 + 媒体库「正在播放」替换（2026-11-01）
26. 设置页音质档位与会员分组（2026-11-01）
27. 右键「添加到歌单」（2026-11-01）

---

## Winamp 5.6.6 GPP / IPC 契约表

来源优先级：SDK 头文件（A）> 运行实测（B）> 反汇编（C）。

| # | 契约 | 值 / 结论 | 等级 |
|---|---|---|---|
| 1 | 插件 Dll 名称 | 常规用途插件必须为 `gen_*.dll` | A |
| 2 | 导出函数 | `winampGetGeneralPurposePlugin` | A |
| 3 | 导出返回类型 | `winampGeneralPurposePlugin*` | A |
| 4 | `version` | `GPPHDR_VER`，本 SDK 为 `0x10` | A |
| 5 | `description` | `char*`，显示在插件列表 | A |
| 6 | `init` 偏移 | `+0x08` | A |
| 7 | `config` 偏移 | `+0x0C`，可为空指针 | A |
| 8 | `quit` 偏移 | `+0x10`，必须与 `config` 同时存在 | A |
| 9 | `hwndParent` 偏移 | `+0x14` | A |
| 10 | `hDllInstance` 偏移 | `+0x18` | A |
| 11 | `init` 成功返回 | `GEN_INIT_SUCCESS` = `0` | A |
| 12 | 回调调用约定 | 默认 `__cdecl`（SDK 未标注其他约定） | A |
| 13 | 退出回调 | 正常 `/QUIT` 会调用 `quit`，可用它停线程/释放端口 | B |
| 14 | `WM_WA_IPC` | `WM_USER`（`0x0400`） | A |
| 15 | `IPC_GETVERSION` | `0` | A |
| 16 | `IPC_ISPLAYING` | `104`；0=停止，1=播放，3=暂停 | A |
| 17 | `IPC_GETOUTPUTTIME` | `105`；wParam 0=ms 位置，1=秒长度，2=ms 长度 | A |
| 18 | `IPC_JUMPTOTIME` | `106`；wParam=目标毫秒，返回 0 成功 | A |
| 19 | `IPC_GETINFO` | `126`；wParam 0=采样率 kHz，1=比特率，2=声道 | A |
| 20 | `IPC_GETLISTPOS` | `125`，当前播放列表位置 | A |
| 21 | `IPC_GET_EXTENDED_FILE_INFOW` | `3026`，Winamp 5.13+ 宽字符元数据查询 | A |
| 22 | 版本拒绝点 | build 3516 在 `0x42E167` 拒绝 `version=0x20` | C |
| 23 | 主窗口类名 | `Winamp v1.x` | A/B |
| 24 | 媒体库窗口类名 | `Winamp Gen` | B |
| 25 | 插件目录 | `<Winamp>\\Plugins` | A |
| 26 | 媒体库插件版本 | `MLHDR_VER = 0x15` | A/B |
| 27 | 媒体库导出 | `winampGetMediaLibraryPlugin` | A |
| 28 | 媒体库 IPC | `WM_ML_IPC = WM_USER+0x1000` | A |
| 29 | Unicode 树节点 | `ML_IPC_TREEITEM_ADDW = 0x133`，结构 `MLTREEITEMW` | A/B |
| 30 | 树节点点击 | `ML_MSG_TREE_ONCLICK=0x101`，`param1` 为插件节点 ID，`param2` 为动作 | A/B |
| 31 | 原生发送 | `ML_IPC_SENDTOWINAMP=0x302` + `ML_TYPE_ITEMRECORDLISTW=6` | A/B |
| 32 | 强制播放 | `mlSendToWinampStruct.enqueue=2` 实测清空并播放 | B |
| 33 | 树节点改名 | `ML_IPC_TREEITEM_SETINFOW=0x135` + `MLTREEITEMINFOW{mask=MLTI_TEXT,handle=...}`；返回 0 但标题已改 | A/B |
| 34 | 按 ID 取句柄 | `ML_IPC_TREEITEM_GETHANDLE=0x120`，param 为节点 ID | A |
| 35 | 选中节点 | `ML_IPC_TREEITEM_SELECT=0x128`，param 为 HANDLE | A |
| 36 | 播放列表条目时长 | `itemRecordW.length` 单位为毫秒；`IPC_WRITEPLAYLIST` 导出已播放条目为正确秒数 | A/B |
| 37 | 写歌单接口 | 新接口 `/weapi/playlist/track/add` 对本会话返回 401，回退 `/weapi/playlist/manipulate/tracks` 成功 | B |
| 38 | WebView2 SDK | `Microsoft.Web.WebView2 1.0.4314.35`，链接 `WebView2LoaderStatic.lib` 后无额外 DLL 依赖 | A/B |
| 39 | 取 CookieManager | `ICoreWebView2::QueryInterface(ICoreWebView2_2)` 后 `get_CookieManager` | A/B |
| 40 | Cookie 列表 | `ICoreWebView2CookieList::get_Count` + `GetValueAtIndex`（无 `get_Item`） | A |
| 41 | 会话加密 | `CryptProtectData` + 固定 entropy `NECloud.session.v1`，文件头 `NECS` + 版本 1 | A/B |
| 42 | 会话广播 | `RegisterWindowMessage(L"NECloud.SessionChanged")` + `HWND_BROADCAST`；接收方不能是 message-only 窗口 | A/B |

### 已踩坑

1. **漏写 `config` 字段**：`quit` 会被 Winamp 当作 `config`，退出时无任何报错但清理不执行。必须按 SDK 原顺序定义结构。
2. **`GPPHDR_VER` 不能随意提高**：`0x10` 已验证；`0x11` 也能加载，`0x20` 被拒绝。正式插件固定 `0x10`。
3. **不要在 `DllMain` 里做重活**：网络、线程、日志文件均放在 `init/quit`。
4. **旧树 API 是 ANSI**：`ML_IPC_ADDTREEITEM` 的 `char*` 按系统代码页解释。UTF-8 标题会乱码，必须使用 `ML_IPC_TREEITEM_ADDW`。
5. **工作线程不要直接 `SendMessage` 到媒体库窗口**：`quit` 在 UI 线程 `join` 工作线程时会死锁。工作线程应 `PostMessage` 到插件自建的消息窗口，由 UI 线程再发 `WM_ML_IPC`。
6. **不要把 M3U URL 直接塞给 `IPC_OPEN_URL` 当播放列表**：实测只会得到 1 条 URL 条目。应解析 M3U 后用 `ML_TYPE_ITEMRECORDLISTW` 注入原生播放列表。

### 当前实现对照

| 实现 | 文件 | 状态 |
|---|---|---|
| GPP 入口 | `src/necloud/gen_necloud.cpp` | 已加载 |
| 内嵌 HTTP | `src/necloud/server.cpp` | 已跑通 |
| 音乐服务 API | `src/necloud/netease.cpp` | 已跑通 |
| weapi 加密 | `src/necloud/crypto.cpp` | 与 Node 基准逐字节一致 |
| ID3 | `src/necloud/id3.cpp` | 已跑通 |
| 媒体库树 | `src/ml_necloud/ml_necloud.cpp` | 已跑通 |
| 原生歌单注入 | `src/ml_necloud/ml_necloud.cpp` | 已跑通 |

---

## Winamp 5.6.6.3516 逆向分析结论（窗口 / 吸附子系统）

| 项 | 值 |
|---|---|
| 样本 | `Winamp\winamp.exe`（只读副本 `re\winamp-5.6.6.3516.exe`） |
| SHA-256 | `3E58FFC3B66A7B9676487E753A0E4DA6968D4754FAF1C68B51B300C625311782` |
| 大小 | 2,326,624 字节 |
| 架构 | PE32 / i386 / 基址 `0x400000` / 无符号（`winampv6.pdb` 未随附） |
| 分析工具 | radare2 6.2.4 |
| 日期 | 2026-10-29 |

> 地址均为**未重定位的 VA**（image base `0x400000`，Winamp 未启用 ASLR）。

---

### 1. 结论摘要

**「把第三方 HWND 加进 Winamp 的窗口表」是可行的。**

Winamp 的窗口吸附不是用 API 实现的，而是一张**进程内单链表**：

| 全局 | 地址 | 含义 |
|---|---|---|
| head | `0x4BE524` | 链表头（节点指针） |
| count | `0x4BE520` | 节点计数 |
| lock | `0x4BE528` | `CRITICAL_SECTION` |

节点结构（实测自插入/遍历代码）：

```
struct SnapNode {          // 由 calloc 分配并 memset(+0x1C, 0, 0x100)
    HWND   hwnd;           // +0x00
    DWORD  flags;          // +0x04   bit3 = 存在第二矩形
    RECT   rect;           // +0x08   左/上/右/下
    ...                    // +0x18
    SnapNode* next;        // +0x1C
    ...                    // +0x20..+0x2B
    RECT   rect2;          // +0x2C   第二矩形（窗口卷起/主窗口客户区）
};
```

链表遍历时对每个节点：跳过自身 → `IsWindowVisible` → 取 `node+8` 的矩形 → 调吸附判定。

---

### 2. 证据链

#### 2.1 窗口类与 WndProc

| 事实 | 地址 | 证据 |
|---|---|---|
| 类名字符串 `"Winamp v1.x"`（UTF-16） | `0x4A4A68` | `rabin2 -z` |
| 类名被拷贝进宽字符缓冲 `0x4C56B0` | `0x4646FD` | `push str.Winamp_v1.x` |
| `WNDCLASSW.style = 8` | `0x464761` | `mov [ebp-0x28], 8` |
| **`lpfnWndProc = 0x465AC5`** | `0x465768` | `mov [ebp-0x24], 0x465ac5` |
| `RegisterClassW` 调用 | `0x46478C` | `call [imp_RegisterClassW]` |
| 主窗口句柄全局 | `0x4C4328` | WndProc 内多处 `push [0x4c4328]` |

主 WndProc `0x465AC5` 用连续比较分发消息（0x1/0x2/0x10/0xF/0x112/0x113/0x111/0x201–0x215/0x233/0x30F…），**本身不处理 `WM_MOVING`**——吸附在“皮肤窗口类”的 WndProc 里（见 2.4）。

#### 2.2 配置项

| 键 | 默认值 | 变量 | 读取点 |
|---|---|---|---|
| `snap` | 1 | `0x4B568F`(byte) | `0x407802` |
| `snaplen` | **10** | `0x4B5710`(byte) | `0x407814` |
| `keeponscreen` | 1 | `0x4B5716` | `0x407883` |

保存点：`0x40852A`/`0x40853C`/`0x408553`。

结论：**吸附阈值默认 10 px，可被 ini 覆盖**；我们自实现时应读取同一 ini 键而不是写死。

#### 2.3 吸附算法本体

| 函数 | 地址 | 作用 |
|---|---|---|
| `SnapRectToOther` | `0x40BE72` | 单对矩形吸附：先判 X 轴重叠→吸上下边；再判 Y 轴重叠→吸左右边 |
| `RectIntersect`(推测) | `0x40BDE7` | 两矩形相交/包含判定（返回位掩码） |
| `ClampToScreen` | `0x40D950` | 屏幕工作区吸附（`keeponscreen`） |
| **`SnapAll`** | **`0x40DA14`** | **入口：`SnapAll(RECT* r, HWND self)`** |

`SnapAll` 内部顺序：

1. `ClampToScreen(rect)`
2. 4 个硬编码窗口（`0x4C0D3C`、`0x4C0D6C`、`0x4C4328` 主窗口、`0x4C0DA0`），各带开关位
3. **遍历链表**（`0x4BE524`），对每个可见窗口调 `SnapRectToOther`

`SnapRectToOther` 的参数约定（实测偏移）：

```
SnapRectToOther(RECT* moving, LONG l, LONG t, LONG r, LONG b)   // 后者为对方矩形，按值传
```

吸附条件：两矩形在某一轴上有重叠 → 该轴的对边距离 ≤ `snaplen` → 平移对齐（吸上/下/左/右）。

#### 2.4 节点插入 / 更新 / 移除

| 操作 | 地址 | 关键指令 |
|---|---|---|
| 插入（头插） | `0x475489`–`0x4754A2` | `inc [0x4BE520]` / `node->next = head` / `head = node` / `LeaveCriticalSection` |
| 插入（另一路径） | `0x40D3DC`–`0x40D3F5` | 同上 |
| 移除（按节点） | `0x40D28B`–`0x40D2B3` | 头节点/中间节点两种分支，`dec [0x4BE520]` |
| 移除（按遍历查找） | `0x4754DF`–`0x475502` | `EnterCriticalSection` → 遍历比对 → 命中后 `CopyRect` |
| 矩形同步 | `0x475502` | `CopyRect(dst = node+8, src = …)` |

窗口卷起/双矩形：`test byte [node+4], 8` 为真时额外维护 `node+0x2C` 的第二矩形。

插入前会把 `node+0x1C` 起 `0x100` 字节清零（`memset`，`0x498CA4` = memset）。

---

### 3. 对项目的直接结论

#### 3.1 能否「填表」：能

插件运行在 `winamp.exe` 进程内，链表和临界区都是普通内存，因此有两种做法：

| 方式 | 做法 | 评价 |
|---|---|---|
| A. 复刻插入 | 自行分配节点（≥ `0x11C` 字节，`+0x1C` 起清 `0x100`），填 `hwnd/rect`，在 `0x4BE528` 临界区内头插并 `inc [0x4BE520]` | **推荐**，不依赖 Winamp 内部函数签名 |
| B. 调内部注册函数 | 复用 `0x40D3DC` 所在函数的入口 | 该块嵌在窗口创建流程中，参数含皮肤度量，风险高 |

#### 3.2 「填表」能得到什么

- **Winamp 的窗口会吸附到我们**：主窗口拖动时，`SnapAll` 遍历链表会看到我们的节点（只要 `IsWindowVisible`）。
- **不会自动让我们吸附到它们**：吸附由**被拖动窗口自己的 WndProc** 发起。所以歌词窗还需在 `WM_MOVING` 里调用 `SnapAll(rect, hwnd)`（`0x40DA14`）。

两者都做，才是完整的「双向原生吸附」。

#### 3.3 必须遵守的约束

1. 所有链表操作必须在 `EnterCriticalSection(0x4BE528)` / `LeaveCriticalSection` 之间。
2. 节点生命周期归我们；窗口销毁前必须摘链并 `free`，否则 Winamp 遍历野指针直接崩。
3. 每次 `WM_MOVE` / `WM_SIZE` 更新 `node+8` 的矩形（Winamp 自己也是这么做的）。
4. 只对 `build 3516` 生效：启动时校验 `winamp.exe` 的 SHA-256 或 `FileVersion`，不匹配则拒绝使用内部地址并降级为自实现吸附。
5. 内部地址属于「版本锁定契约」，任何 Winamp 换版本都必须重新核对。

---

### 4. 验证结果（2026-10-29 实测）

#### 4.1 已解决

| 原 `[待验]` 项 | 结论 | 证据 |
|---|---|---|
| `0x4C0D3C` / `0x4C0D6C` / `0x4C0DA0` 对应窗口 | **播放列表编辑器 / 均衡器 / 视频窗口** | 活进程读全局 + `EnumWindows` 比对，见 4.2 |
| `0x4C2508` 的含义 | 第 4 个硬编码窗口（`0x4C0DA0`）的**开关**，当前为 0，该分支不生效 | 同上 |
| `0x41B18F` 的签名 | 不是“移动处理”，而是**窗口对象注册/更新**：`eax`=hwnd（隐式），栈参 `(idOrFlags, RECT*, extra)`；内部先调 `0x41AF5A` 由 id 取窗口对象，再把节点挂在 `object+0x18` 处并头插链表 | 静态：`0x41B18F` 起 45 条指令 |

#### 4.2 实测数据（pid 22532，Winamp 5.666）

```
[0x4C4328] = 0x00250928  Winamp v1.x   "Winamp 5.666 Build 3516"   [0,1439,550,1671]
[0x4C0D3C] = 0x000D04A0  Winamp PE     "Winamp 播放列表编辑器"      [1751,557,2301,847]
[0x4C0D6C] = 0x000807B6  Winamp EQ     "Winamp 均衡器"              [1751,325,2301,557]
[0x4C0DA0] = 0x0038084C  Winamp Video  "Winamp 视频"                [2120,249,2395,481]
[0x4C2508] = 0x00000000  （开关关闭）

snap list: count=2  head=0x08906588
  #0 node=0x08906588 hwnd=0x001909C8  rect=[2026,209,2476,557]  next=0x078080C0  Winamp Gen "Queue Manager"
  #1 node=0x078080C0 hwnd=0x00060226  rect=[431,257,2481,373]   next=0x00000000  Winamp Gen "Winamp 媒体库"
```

#### 4.3 由实测得出的重要修正

1. **链表里只有 `Winamp Gen` 类窗口**（媒体库、Queue Manager），主窗口/播放列表/EQ **不在链表里**——它们是 `SnapAll` 里的 4 个硬编码比较项。
2. 因此，插件创建的窗口（`Winamp Gen` 类）**天然属于链表这一侧**：插入链表即可被 Winamp 吸附，不需要动硬编码部分。
3. 节点并非独立分配：它是更大窗口对象的一部分，节点基址 = `object + 0x18`；`memset(node+0x1C, 0, 0x100)` 清的是对象尾部。自实现时可只分配 `0x40` 字节以上的独立节点，因为吸附遍历只读 `+0 / +4 / +8 / +0x1C`。

#### 4.4 端到端验证（已完成）

测试插件在 `winamp.exe` 进程内插入独立节点后，直接调用 `SnapAll`：

| 验证 | 实测 | 结论 |
|---|---|---|
| 插入后遍历 | 探针 `left` 从 `-1775` 变为 `-1780`（测试窗右缘） | **通过**：`SnapAll` 确实读取第三方节点 |
| 摘链后遍历 | 同位置探针保持 `-1775`，`count` 从 2 回落为 1 | **通过**：移除后不再参与吸附，链表计数正确 |
| 重新挂回 | `count` 恢复为 2 | **通过**：节点可重复挂载 |

原始日志：

```
[nesnap] snap probe visible=1 self=0x0026027C before=[-1775,310] after=[-1780,310] moved=1
[nesnap] remove probe before=[-1775,310] after=[-1775,310] moved=0 count=1
[nesnap] node reinserted: hwnd=0x003108D8 node=0x008ED980 rect=[-2180,200,-1780,420] count=2
```

说明：

- 进程内 `SnapAll` 调用与皮肤窗口拖动时走的是同一实现，参数顺序已由反汇编确认（`__cdecl (RECT*, HWND)`）。
- 真实鼠标拖动尚未自动化复测；该路径只额外涉及 Winamp 皮肤窗口发送 `WM_MOVING`，不影响链表遍历结论。

#### 4.5 多显示器约束（新增）

实测桌面布局：

| 显示器 | 区域 | 工作区 |
|---|---|---|
| DISPLAY1（主） | `0,0 – 2560×1440` | `0,0 2560×1398` |
| DISPLAY2（副，左侧） | `-2560,0 – 2048×1152` | `-2560,0 2048×1110` |

硬约束：

- 歌词窗/登录框/菜单等**一切自建窗口**必须以 `MonitorFromWindow(winampMain, MONITOR_DEFAULTTONEAREST)` 为锚点，不得使用 `(0,0)` 或主屏坐标。
- 全部坐标计算使用**虚拟桌面坐标**，天然支持负坐标。
- 处理 `WM_DISPLAYCHANGE` / `WM_SETTINGCHANGE`：显示器增删或分辨率变化后重新计算锚点，避免窗口留在已断开的屏幕上。
- 若 Winamp 主窗口跨屏，取与其重叠面积最大的显示器。

#### 4.6 GPP 回调结构修正（实测）

早期测试插件漏掉了 `config` 字段，导致退出时 `quit` 从不被调用。对照 SDK `GEN.H`：

```c
typedef struct {
  int version;
  char *description;
  int (*init)();
  void (*config)();
  void (*quit)();
  HWND hwndParent;
  HINSTANCE hDllInstance;
} winampGeneralPurposePlugin;
```

| 事实 | 结论 | 证据 |
|---|---|---|
| `config` 位于 `+0x0C`，`quit` 位于 `+0x10` | 漏字段会把 `quit` 错当 `config`，退出回调静默丢失 | SDK `GEN.H` + 实测 |
| `GPPHDR_VER = 0x10` | 补上 `config` 后正常加载，`/QUIT` 时日志出现 `[necloud] quit` | 实测 |
| `quit` 中可安全执行 `Stop + join` | 端口在进程退出前释放，`netstat` 无监听残留 | 实测 |

---

### 5. 下一步

1. 把 `SnapAll` 调用封装进歌词窗的 `WM_MOVING` 处理，形成双向吸附。
2. 在正式插件中把窗口锚点统一改为 `MonitorFromWindow(winampMain, MONITOR_DEFAULTTONEAREST)`，禁止硬编码副屏坐标。
3. 进入 M1：实现内嵌 HTTP 源（`/s/<id>.mp3`、Range、ID3、随机端口回退）。

---

## 音乐平台 × Winamp 原生插件开发规范与工作步骤

> 当前状态（2026-10-29）：M0、M1、M2 完成。媒体库树、真实歌单、喜欢列表、最近播放与原生播放列表注入均已实测；
> 歌单增量同步（新增/删除/改名/重排/加歌）已实测，见 `docs/playlist-sync.md`。
> M3 核心完成：WebView2 扫码登录窗、cookie 抓取链路、DPAPI 会话存储与跨插件刷新均已跑通，
> 真实扫码一步待用户操作，见 `docs/m3-results.md`。
> 详细记录见 `docs/sdk-notes.md`、`docs/re-findings.md`、`docs/m1-results.md`、`docs/m2-results.md`。

| 项 | 值 |
|---|---|
| 版本 | v1.0 |
| 日期 | 2026-10-29 |
| 状态 | 立项规范（尚未开始编码） |
| 适用 | Winamp 5.6.6 build 3516 (x86) + NECloud（VIP 110） |
| 目标 | 以进程内原生插件实现，做到用户无法分辨「本地文件」与「在线音频流」 |

---

### 0. 阅读约定

本文所有结论都带证据标记，**禁止把未标记的内容当作事实使用**：

| 标记 | 含义 | 使用规则 |
|---|---|---|
| `[已验]` | 本机实测或已核对文件 | 可直接作为实现依据 |
| `[头文件]` | 来自 SDK 头文件逐字段核对 | 可直接作为实现依据，需记录文件名与行号 |
| `[待验]` | 有明确验证方法但尚未执行 | **不得**据此写实现 |
| `[推断]` | 仅推理，无权威来源 | 只能用于提出假设，必须配验证方法 |

写代码时若发现缺少依据，回填本文件，不允许「先写着看」。

---

### 1. 目标与验收标准

#### 1.1 目标定义

不是「让 Winamp 播放在线音乐」，而是**把音乐平台做成 Winamp 内部的一个音乐源**：

- 所有交互入口在 Winamp 自身 UI 内（媒体库、右键菜单、播放列表、热键、托盘）。
- 所有元数据走 Winamp 自己的显示通道（列表行、主窗口、文件信息、ATF）。
- 不依赖常驻外部进程，不依赖用户先开一个网页。
- 解码、EQ、DSP、可视化、输出插件全部使用 Winamp 原生链路。

#### 1.2 可测验收标准（全部满足才算达标）

| # | 验收项 | 判定方法 |
|---|---|---|
| 1 | 播放列表行显示 `NECloud · 歌手 - 歌名` | 截图比对，非 URL |
| 2 | 主窗口显示 `320 kbps / 44 kHz / stereo` | 截图，与本地 320k MP3 一致 |
| 3 | 时长与网页一致（±1 s） | 对比音乐平台网页与 Winamp 进度条 |
| 4 | 任意位置拖动进度条，声音连续无爆音 | 10 次随机拖动，听感 + 波形 |
| 5 | 同一首歌连续 3 次请求，ID3 tag 字节数完全一致 | 抓包比对 `Content-Length` |
| 6 | scrobbler 类插件能正确分离 artist / title | 插件日志 |
| 7 | 媒体库出现「NECloud」节点并可展开 | 截图 |
| 8 | 粘贴歌单链接到 Winamp 后 3 秒内开始播放 | 秒表 |
| 9 | 换 3 套经典皮肤，歌词窗配色跟随 | 截图比对 |
| 10 | 关闭 Winamp 后无残留进程、无端口占用 | 任务管理器 + `netstat` |

---

### 2. 环境事实（核查于 2026-10-29）

#### 2.1 Winamp

| 项 | 值 | 标记 |
|---|---|---|
| 版本 | 5.6.6.3516（FileVersion / ProductVersion 一致） | `[已验]` |
| 位数 | x86（32 位进程） | `[已验]` |
| 安装目录 | `Winamp` | `[已验]` |
| 插件目录 | `Winamp\Plugins` | `[已验]` |
| 当前皮肤 | Winamp Modern，`dsize=1`（双倍大小） | `[已验]` |
| 语言包 | `Winamp-zh-cn.wlz` | `[已验]` |

与项目直接相关的现有插件（**只读参考，不修改、不替换**）：

| DLL | 用途 | 对本项目的意义 |
|---|---|---|
| `in_mp3.dll` | MP3/HTTP 流解码 | **第一版解码方**，必须复用 |
| `in_flac.dll` | FLAC 解码 | 无损档位依赖它 |
| `gen_ml.dll` | 媒体库宿主 | 我们注册 ML 节点的宿主 |
| `ml_online.dll` | 官方在线服务节点（已停服） | 融合切入点：占据其位置 |
| `gen_jumpex.dll` | Jump to File (JTFE) | 列表行文本必须利于其搜索 |
| `gen_hotkeys.dll` | 全局热键 | 避免与之冲突 |
| `gen_tray.dll` | 托盘 | 热键/托盘优先复用，不重复造 |
| `out_ds.dll` / `out_wave.dll` | 输出 | 我们不碰 |
| `vis_milk2.dll` / `vis_avs.dll` | 可视化 | 自动受益，无需适配 |

#### 2.2 工具链

| 项 | 值 | 标记 |
|---|---|---|
| Visual Studio | 2022 Build Tools | `[已验]` |
| MSVC 版本 | 14.44.35207 | `[已验]` |
| x86 编译器 | `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.44.35207\bin\Hostx86\x86\cl.exe` | `[已验]` |
| 环境脚本 | `...\VC\Auxiliary\Build\vcvars32.bat` | `[已验]` |
| Windows SDK | 10.0.26100.0 | `[已验]` |
| `cl.exe` 在 PATH | 否（需先调 vcvars32） | `[已验]` |
| Node.js | v24.13.0（仅用于现有原型与对照测试） | `[已验]` |

结论：**x86 原生插件具备立即开工条件**，不需要额外安装。

#### 2.3 已有原型（`ne-proxy/`，作为事实基准）

这些是已经跑通的结论，作为 C++ 实现的**对照物**，不是要保留的最终形态：

| 事实 | 值 | 标记 |
|---|---|---|
| 直链接口 | `/weapi/song/enhance/player/url/v1`，`level=standard/higher/exhigh/lossless` 均可用 | `[已验]` |
| 匿名 VIP 曲目 | 仅 45 秒试听（721023 字节） | `[已验]` |
| 老接口 `/song/media/outer/url` | 已失效（302 → `/404`） | `[已验]` |
| CDN 鉴权 | 必须携带**会话真实** `_ntes_nuid`，随机生成 → `403 x-auth-msg: auth failed - origin failed` | `[已验]` |
| 二维码登录 API | `/weapi|/eapi|/api/login/qr/key` 全部 404 | `[已验]` |
| 登录替代方案 | 独立 Edge + CDP `Storage.getCookies` 抓整套 cookie | `[已验]` |
| M3U | 必须 UTF-8 **BOM** + CRLF，否则中文乱码 | `[已验]` |
| Range | 206 正常，`Content-Range` 总长 = 文件长 + tag 长 | `[已验]` |
| 基准样本 | id=1901371647：`br=320001`，`size=10242285`，tag=41，对外 `10242326` | `[已验]` |
| ID3 | 注入 `TIT2` 后标题正确显示 | `[已验]` |

---

### 3. 工作方法（硬规则）

#### 3.1 证据等级

| 等级 | 来源 | 例 |
|---|---|---|
| A | 权威规范 / SDK 头文件 / 官方文档 | `in2.h` 的 `In_Module`、RFC 7233 |
| B | 可运行的开源实现（同版本、同架构） | 能在 5.666 x86 加载的 `ml_` 插件源码 |
| C | 可观测行为（调试器、抓包、日志） | 观测 `IPC_SETPLAYLISTTITLE` 实际载荷 |
| D | 推理 / 记忆 | 「应该是 218 吧」 |

规则：

1. **参考优先于推理。** 能读头文件就读头文件，能读源码就读源码，能实测就实测。
2. **低等级不得覆盖高等级。** D 只能提假设，必须立刻用 A/B/C 验证。
3. **有 A 不猜 B，有 B 不自己设计。**
4. **冲突必须记录**：B 与 C 不一致时，写清观测条件，不擅自取舍。

#### 3.2 参考源码的正确用法

| 要做 | 不要做 |
|---|---|
| 提取函数签名、字段偏移、调用顺序、失败返回值 | 整段复制粘贴 |
| 读懂「谁分配谁释放 / 回调在哪个线程 / 失败返回什么」 | 只看主流程 |
| 核对源码面向的 Winamp 版本与架构 | 直接套 2.x 时代代码 |
| 落地前核验仓库存在、许可证、最后提交时间 | 凭印象引用仓库 |

许可证红线：GPL 类源码**只取事实，不取表达**；需要复制时先记录许可证并评估传染性。

#### 3.3 契约表先行

建 `docs/sdk-notes.md`，每条一行：

```
事实 | 来源（文件+版本+行号） | 等级 | 是否实测 | 备注
```

**未进契约表的接口细节，不得写进实现。**

#### 3.4 差分测试（golden vector）

凡是 JS 版已跑通的逻辑，C++ 实现必须与输出**字节一致**：

- weapi 加密：同输入 → 输出 hex 完全相同。
- ID3 tag：同曲目 → tag 字节完全相同（含 syncsafe 长度）。
- M3U：同歌单 → 文件字节相同（含 BOM）。
- HTTP 响应头：同请求 → `Content-Length` / `Content-Range` 相同。

先写对照脚本固化基准，再写实现去追基准。

---

### 4. 工程规范

#### 4.1 目录结构

```
winamp/
├─ docs/
│   ├─ PLUGIN-PLAN.md        本文件
│   ├─ sdk-notes.md          SDK 契约表（事实来源登记）
│   └─ test-vectors/         golden vector（json/bin）
├─ src/
│   ├─ necore/               静态库：API、缓存、tag、加密
│   ├─ gen_necloud/          gen + ML 插件
│   ├─ in_necloud/           in_ 插件（M7 才启动）
│   └─ common/               公共头、日志、RAII
├─ build/                    构建输出（不入库）
├─ ne-proxy/                 现有 Node 原型（对照物，冻结）
└─ Winamp/                   便携 Winamp（不改动其原有文件）
```

#### 4.2 命名

| 对象 | 规则 | 示例 |
|---|---|---|
| DLL | `gen_necloud.dll` / `in_necloud.dll` | 前缀必须匹配插件类型 |
| 源文件 | 小写下划线 | `http_source.cpp` |
| 类 | PascalCase | `HttpSource` |
| 函数 | PascalCase（Win32 风格） | `ResolveSongUrl` |
| 全局/静态 | `g_` 前缀 | `g_session` |
| 资源 ID | `IDR_` / `IDD_` 前缀 | `IDD_LOGIN` |
| 配置键 | `necloud_` 前缀 | `necloud_port` |

#### 4.3 构建配置（强制）

| 项 | 值 | 原因 |
|---|---|---|
| 平台 | **Win32 / x86** | Winamp 是 32 位进程 |
| 运行时库 | **/MT（静态 CRT）** | 免运行库依赖 |
| 标准 | C++17 | 够用且编译器支持完整 |
| 字符集 | Unicode | 中文路径 |
| 异常 | 允许内部使用，**禁止跨 DLL 边界** | 防止插件崩溃连坐 |
| 优化 | Release: /O2 /GL，Debug: /Od /RTC1 | |
| 导出 | `extern "C" __declspec(dllexport)`，**cdecl** | Winamp 按名查找 |

> 常见坑：忘记 x86 会得到一个「能在资源管理器里看到、但 Winamp 永远不加载」的 DLL，且没有任何报错。

#### 4.4 编码规范

1. **错误处理**：所有入口返回明确错误码，不抛异常到边界外；每个 `new`/`Create*` 有对应释放，优先 RAII。
2. **线程**：Winamp 主线程**绝不做网络 I/O、不 sleep、不 join**。网络与解码各自独立线程，用有界队列通信。
3. **超时**：所有 HTTP 连接 8 s、接收 15 s，DNS 5 s。无超时的调用视为缺陷。
4. **日志**：统一 `NELog(level, fmt, ...)`，输出 `OutputDebugString` + 滚动文件（≤2 MB × 3）。日志**不得**包含完整 cookie。
5. **字符串**：内部统一 `std::wstring`/UTF-16；与 Winamp 的 `char*` 接口用 UTF-8 转换，转换函数集中在一处。
6. **JSON**：单头库（nlohmann 或等价），解析失败必须走降级路径，不得崩溃。
7. **整数**：文件长度/偏移一律 `int64_t`，禁止 `int` 承载字节数。
8. **资源**：图标/位图随皮肤变化时提供多套，缺失时用内置默认，不得空白。

---

### 5. 工作步骤

每个阶段都遵循同一节奏：**读参考 → 写契约 → 写对照 → 实现 → 验收 → 记录**。

#### M0 立项准备（0.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 拿到 SDK 事实 + 空插件被 Winamp 识别 |
| 前置 | 无 |
| 步骤 | 1) 获取 Winamp 5.666 SDK（`in2.h`/`gen.h`/`ml.h`/`wa_ipc.h`）<br>2) 逐字段核对并写入 `sdk-notes.md`<br>3) 建 `src/common` 日志与 RAII 骨架<br>4) 编一个空 `gen_necloud.dll`，导出 `winampGetGeneralPurposePlugin`<br>5) 放入 `Plugins\`，启动 Winamp |
| 产出 | `sdk-notes.md`（≥20 条契约）、可加载空 DLL |
| 验收 | 偏好设置 → 插件 → 常规用途 中出现条目；退出无崩溃 |
| 回退 | 若 SDK 缺失，先用现有 `gen_*.dll` 的导出表反查最小签名（IDA/`dumpbin /exports`），并在契约表标注来源等级 C |

#### M1 内嵌 HTTP 源（2 天）

| 项 | 内容 |
|---|---|
| 目标 | 不依赖 Node，插件自身提供可播流 |
| 步骤 | 1) `IOCP` 或线程池实现最小 HTTP 服务（仅 GET/HEAD，仅 127.0.0.1）<br>2) 实现 `/s/<id>.mp3`：解析直链 → 转发 → 注入 ID3<br>3) Range 分段与 `Content-Range` 计算<br>4) 启动时绑定端口，失败回退随机并在 ini 记录<br>5) 退出时干净关闭 |
| 产出 | `gen_necloud.dll` 可独立供流 |
| 验收 | 本节 1.2 的第 2/3/4/5 条全过；关闭 Winamp 后端口释放 |
| 回退 | 先复用 `ne-proxy` 作为外部源验证 UI，再切内嵌 |

#### M2 媒体库节点（1.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 「NECloud」出现在媒体库树中 |
| 步骤 | 1) 按 `ml.h` 注册 ML 插件，拿到 `ml` 函数表<br>2) `AddTreeItem` 挂根节点与子节点<br>3) 子节点点击 → 生成播放列表条目<br>4) 图标按 16×16 规范提供，跟随皮肤<br>5) 卸载时移除节点，避免残影 |
| 产出 | 可展开的节点树 |
| 验收 | 展开/折叠/切换歌单 20 次无泄漏、无崩溃 |
| 回退 | 若树接口不稳，先只做一层节点 + 右键菜单入口 |

> 实测完成（2026-10-29）：Unicode 根节点 + 3 个固定节点 + 57 个真实歌单；喜欢列表 1774 首、最近播放 100 首通过 `ML_TYPE_ITEMRECORDLISTW` 注入原生播放列表；展开/折叠 20 轮通过。详见 `docs/m2-results.md`。

#### M3 登录（1.5 天）

| 项 | 内容 |
|---|---|
| 目标 | 插件内完成登录，重启保持 |
| 步骤 | 1) 内嵌 WebView2 宿主窗口，套用 Winamp 配色<br>2) 加载 `music.163.com`，用户扫码<br>3) `ICoreWebView2CookieManager::GetCookies` 取整套 cookie<br>4) `CryptProtectData` 加密存 `%APPDATA%\Winamp\necloud.session`<br>5) 启动时解密校验（调 `account()`） |
| 产出 | 登录对话框 + 会话存储 |
| 验收 | 扫码一次，重启 Winamp 仍为登录态；cookie 文件中无明文 `MUSIC_U` |
| 回退 | WebView2 缺失时降级为「系统浏览器登录 + 粘贴」 |

#### M4 元数据与封面（1 天）

| 项 | 内容 |
|---|---|
| 目标 | 列表行、文件信息、ATF 全部正确 |
| 步骤 | 1) `TIT2/TPE1/TALB` 分帧写入，**音频流不写 APIC**<br>2) 封面独立落盘 `necloud_covers\<songId>.bin`（临时文件 + `MoveFileEx` 原子替换，30 天 / 256 MiB 上限）<br>3) `GET /api/cover?id=&url=` 命中磁盘缓存直接返回，未命中才回源 CDN<br>4) 注册 `svc_albumArtProvider`，`ProviderType()` **必须返回 `ALBUMARTPROVIDER_TYPE_EMBEDDED`**<br>5) 播放开始用 `IPC_SETPLAYLISTTITLE` 回写行标题 |
| 产出 | 封面缓存 + 原生 Album Art provider |
| 验收 | 列表封面与原生「专辑画面」在切歌后 1 s 内更新，且封面不再占用音频流首包时间 |
| 回退 | 缓存缺失时 provider 返回 `ALBUMARTPROVIDER_FAILURE`，窗口显示默认占位图，不影响播放 |

> 为什么是 `EMBEDDED`：`Src/albumart/AlbumArt.cpp`（官方 `alexfreud/winamp` 源码）中
> `AlbumArt::GetAlbumArt()` 先遍历 `ALBUMARTPROVIDER_TYPE_EMBEDDED` 的 provider，
> 随后执行 `if (PathIsURLW(filename)) return ALBUMART_FAILURE;`。
> 因此 `DATABASE` 类型的 provider 对 `http://` 流永远不会被调用；设为 `EMBEDDED`
> 是让原生窗口读到我们缓存封面的唯一无侵入路径。

#### M5 歌词窗（2 天）

| 项 | 内容 |
|---|---|
| 目标 | 像皮肤的一部分 |
| 步骤 | 1) 解析 `.wsz` 中 `pledit.txt` / `viscolor.txt`<br>2) 无边框窗口 + `SetWindowPos` 吸附<br>3) `IPC_GETOUTPUTTIME` 100 ms 定时取位置<br>4) LRC 解析（多时间戳、排序、去重）<br>5) 双击行跳转、±0.5 s 校准 |
| 产出 | 歌词窗 |
| 验收 | 1.2 的第 9 条；暂停/拖动后 300 ms 内对齐 |

#### M6 安装与预置（1 天）

| 项 | 内容 |
|---|---|
| 目标 | 双击安装即可用 |
| 步骤 | 1) 安装器复制 DLL 到 `Plugins\`<br>2) 预置 `winamp.ini`（展开节点、默认皮肤）<br>3) 注册卸载项与回滚点<br>4) 首次启动引导登录 |
| 产出 | 安装包 |
| 验收 | 干净环境安装 → 打开 Winamp → 能播 |

#### M7 输入插件与自定义协议（可选，3 天+）

| 项 | 内容 |
|---|---|
| 目标 | `necloud://<id>` 成为一等公民 |
| 步骤 | 1) `in_necloud.dll` 导出 `winampGetInModule2`<br>2) 实现 `open/play/pause/stop/getlength/getoutputtime/setoutputtime`<br>3) 自解码（minimp3 / dr_flac）并接 `outMod`<br>4) 精确 seek 与结束上报 |
| 验收 | 协议入列可播；EQ/DSP/可视化仍工作 |
| 风险 | 自解码等于接管整条链路，需重新验证 gapless / crossfade |

---

### 6. 关键技术规范

#### 6.1 内嵌 HTTP 源

- 只监听 `127.0.0.1`；每进程随机 token 校验（`?k=`），拒绝无 token 请求。
- 固定端口默认 `12787`，占用则随机，写入 ini；歌单条目不写死端口（由插件生成时注入当前端口）。
- 并发上限 8 连接，单连接缓冲区 64 KB；超限直接 503，不排队到内存爆。
- `HEAD` 必须返回与 `GET` 一致的 `Content-Length`（含 tag），否则 Winamp 进度条错乱。
- **铁律：同一首歌的 tag 长度在同一会话内恒定。** 封面必须落盘或负缓存后才能参与计算。

#### 6.2 API 层

- `WinHTTP` + `WINHTTP_FLAG_SECURE`；不复用系统 IE 代理设置，代理配置读 Winamp 自身设置或 ini。
- 加密：`BCrypt` 做 AES-128-CBC 与 RSA（指数 0x10001）；实现后必须与 `neapi.mjs` 输出逐字节比对。
- Cookie 字符串集中构造，顺序固定：`MUSIC_U; __csrf; _ntes_nuid; NMTID; ...`。
- 错误码映射：`-110` → 需登录；`-460` → 频率限制（退避）；`404` → 资源下架。
- 失效判定：CDN 返回 `403` 且带 `x-auth-msg` → 会话失效，提示重新登录，不重试。

#### 6.3 媒体库节点

- 节点数据用 `AddTreeItem` 的 `lParam` 传自有结构，**生命周期由插件管理**（`RemoveTreeItem` 时释放）。
- 所有 ML 回调假设在 UI 线程执行；跨线程访问必须 `PostMessage` 回主线程。
- 图标规格：16×16，32 位 BMP 带 alpha；跟随皮肤时按当前皮肤色重绘，不硬编码颜色。

#### 6.3.1 列表与换皮肤约束

- 曲目列表必须使用 `LVS_OWNERDATA` 虚拟列表：`FillView()` 只做
  `LVM_SETITEMCOUNT`，行文本/封面在 `LVN_GETDISPINFO(W/A)` 里按需返回。
  禁止逐行 `ListView_InsertItem` + `ListView_SetItemText`（1774 行实测 732 ms）。
- 行文本缓冲区（`row_index` / `row_duration`）与 `tracks` 同生命周期，
  重建列表时一并重建；`row_by_id` 只用于 O(1) 定位封面刷新行。
- 封面缩略图跨视图共享（`g_thumb_cache`，32×32 BGRA，上限 2048 条）：
  视图重建时直接 `ImageList_Add`，不再重新走 HTTP + GDI+ 解码。
- 换皮肤行为（实测）：
  - 经典 `.wsz` → `.wsz`：Winamp 复用媒体库视图，不触发 `ML_MSG_TREE_ONCREATEVIEW`；
  - 切到 Big Bento 等现代皮肤：首次进入媒体库页签会重建视图，触发一次
    `ONCREATEVIEW → FillView`。
  - 皮肤引擎自身耗时（用 `IPC_SETSKINW` 实测）：经典皮肤约 0.39 s，
    现代皮肤 1.4–1.8 s；**禁用本插件两个 DLL 后测得同样数值**，
    说明该耗时来自 Winamp 皮肤引擎，不属于插件开销。
- 任何新增的列表操作都要在 `WM_SETREDRAW FALSE` 之外验证：虚拟列表下
  只能 `ListView_RedrawItems` 单行，禁止整表 `InvalidateRect`。

#### 6.3.2 2.x 经典皮肤卡顿：UIA 轮询放大重绘（已修复）

**症状**：经典 `.wsz` 皮肤（实测 `the_Cube_v2_by_Kuki.wsz`）下滚动曲目列表时，
每隔约 1 秒出现一次 180–450 ms 的整窗停顿；同一份代码在 Big Bento 下流畅。

**定位过程（全部为实测）**

| 实验 | 结果 |
| --- | --- |
| 视图可见，滚动原生 `SysTreeView32` | avg 33.2 / p95 439 ms |
| 仅隐藏我们的 ListView，同一树控件 | avg 0.57 / p95 4.18 ms |
| 视图可见，滚动我们的列表 30 次 | p50 6.9 / p95 307 / max 433 ms |
| 空闲时 `SendMessageTimeout(WM_NULL)` 采样 | 每 1.00 s 一次、约 190 ms |
| 挂起 UIA 轮询进程后 | 8 s 内 0 次 >50 ms，恢复进程后立刻复现 |

UI 线程停顿样本落在 `uiautomationcore.dll+0xA0E34`、`OLEACC.dll+0x100C0`、
`win32u.dll` 消息派发。结论：**外部 UI Automation 客户端每秒枚举一次列表的
无障碍对象树**，comctl32 v5 用 MSAA 代理构建 100 行 × 6 列对象，单次占用 UI
线程约 190 ms；经典皮肤的重绘路径把它放大成 400 ms 级卡顿。原生树控件同样
中招，因此与虚拟列表逻辑无关（`ListViewHook` 从未记录到 >25 ms 的 paint）。

**修复：列表不向 UIA 暴露 MSAA 对象（`[ml] uia_opt_out=1`，默认开）**

- `ListViewHook` 收到 `WM_GETOBJECT`（`OBJID_CLIENT` 或 `UiaRootObjectId`）且
  `uia_opt_out=1` 时直接返回 0：客户端拿不到对象就停止枚举，省掉 190 ms/次的
  行列对象重建，列表保持原生绘制路径。日志：
  `[ml] uia object suppressed item=...`（每视图一次）。
- 代价：屏幕阅读器看不到列表行。需要无障碍时置 `uia_opt_out=0`，同时接受
  UIA 客户端每秒枚举一次的停顿。

**已废弃：`WS_EX_COMPOSITED` 方案（2026-11-09 实测不可用）**

早期版本在检测到 UIA 客户端时动态加 `WS_EX_COMPOSITED`，想让 DWM 离屏合成
列表子树。实测在本宿主里会让列表**完全停止绘制**：

- `LVM_GETITEMCOUNT` = 1775、状态栏「共 1775 首」，但列表区域全透明，
  能看到后面的其它窗口；`RedrawWindow` / `InvalidateRect` 均无效。
- 宿主窗口本身是 `WS_EX_LAYERED`（媒体库外壳 `exstyle=0x80018`），合成后的
  子窗口被重定向到离屏表面，不再参与宿主绘制。
- 这台机器上的 UIA 客户端（`codex-computer-use`）在视图创建后约 20 ms 内就会
  发 `WM_GETOBJECT`，所以每个视图都必然中招，而不是偶发。

该分支已删除，日志里的 `accessibility client detected, composited enabled` 不再出现。

**实测对照**

| 条件 | p50 | p95 | max |
| --- | --- | --- | --- |
| 无 UIA 客户端，默认路径（550×464） | 1.97 ms | 4.80 ms | 5.87 ms |
| 无 UIA 客户端，默认路径（900×700） | 0.16 ms | 1.63 ms | 5.24 ms |
| 有 UIA 轮询 + 无合成（旧） | 0.6 ms | 444–447 ms | 452–884 ms |
| 有 UIA 轮询 + `uia_opt_out=1`（550×464，20 s / 1057 次采样） | 0.16 ms | 0.80 ms | 11.6 ms（>50 ms 0 次） |

空闲 CPU（经典皮肤、媒体库打开、视图可见）：16.7% → 6.24%，与禁用两个插件
DLL 的基线 6.2% 持平。停顿检测（15 s，25 ms 采样）：>50 ms 0 次，最大 5 ms。

**配套代码**

- `CreateView()`：列表只用 `WS_EX_CLIENTEDGE`，任何情况下都不加合成样式。
- `ListViewHook()`：`WM_GETOBJECT` 且 `[ml] uia_opt_out=1` 时返回 0，并置
  `view->uia_suppressed_logged` 只记一次日志。
- `StallWatchdog()`：`[ml] stall_probe=1` 时每 70 ms 探测 UI 线程，超时挂起取
  EIP，写 `%APPDATA%\Winamp\necloud-stall.log`（独立文件与写锁）。默认关。

**复现命令**

```powershell
& "$env:SystemRoot\SysWOW64\WindowsPowerShell\v1.0\powershell.exe" -ExecutionPolicy Bypass `
  -File "tools\list-fix-probe.ps1" -Variant baseline -Rounds 30
& "$env:SystemRoot\SysWOW64\WindowsPowerShell\v1.0\powershell.exe" -ExecutionPolicy Bypass `
  -File "tools\list-fix-probe.ps1" -Variant composited -Rounds 30
```

#### 6.4 元数据与 ID3

- 帧顺序固定：`TIT2 → TPE1 → TALB → TYER → APIC`，便于比对。
- 版本用 ID3v2.3；帧长度用普通 32 位大端，tag 头用 syncsafe，二者不可混用。
- 文本编码 UTF-16LE + BOM（`FF FE`），兼容 Winamp 5.666。
- 封面：`APIC`，MIME `image/jpeg`，图片类型 `0x03`，描述为空。
- 单 tag 上限 256 KB；超限先降封面分辨率，再不行就丢弃 APIC 并记日志。

#### 6.5 歌词窗

**S0 结论（2026-11-12 实测：Winamp 5.666，Winamp Modern + AMPBOY / CORE / the_Cube_v2 三套 2.x 皮肤）**

采用 SDK 官方嵌入窗口（`IPC_GET_EMBEDIF`，505），不自建顶层窗口，也不注入 `0x4BE520`。

窗口链（实测）：

```
BaseWindow_RootWnd        Winamp 的窗口框架（皮肤标题栏、关窗按钮）
 └ Winamp Gen            IPC_GET_EMBEDIF 返回的 g_frame
     └ NECloud.LyricView  自绘子窗口（GDI 双缓冲）
```

- **菜单**：`flags = EMBED_FLAGS_NOWINDOWMENU`，自己往主菜单插一条常驻项（`0x4E57`）。
  gen_ff 的自动项（实测 `43002`）只在窗口可见时出现，隐藏后就没有入口了，不能当唯一入口。
- **吸附**：Winamp 框架自带。实测把窗口放到主窗口右侧 6 px，拖一下松手，
  `gapX` 从 6 变 0、`gapY` 归 0。不需要 `WM_MOVING` 里调 `SnapAll`。
- **换皮肤**：三套 `.wsz` 切换后子窗口与内容都存活，标题栏由 Winamp 重绘。
  注意 `IPC_SETSKINW`(199) 要传进程内字符串，且两次切换之间至少间隔 4–6 s，
  否则后一次会被静默丢弃。
- **退出**：`[lyric] shutdown` 正常，事件日志无 APPCRASH。
- **位置**：现代皮肤把 embed 窗口布局存在 `studio.xnf` 的
  `<section name="NECloud 歌词">`。Winamp 每次显示时按自己的布局摆放，
  外部 `SetWindowPos` 会被拒（返回 TRUE 但位置不变）。→ 位置交给 Winamp 管；
  `necloud.ini [lyric]` 只作为创建时的建议值，不要试图强推。
- **`IPC_EMBED_ISVALID`(533)** 在本 build 恒返回 0，不能作为判定依据；
  以窗口链、菜单项是否存在为准。
- 拖动落盘只在 `WM_EXITSIZEMOVE`。`WM_MOVE` 里写 ini 会在拖动时造成连续 IO。
- 外部 `SetWindowPos` 会被 gen_ff 的 `WM_WINDOWPOSCHANGING` 否决（返回 TRUE 但位置不变）；
  带 `SWP_NOSENDCHANGING` 可以绕过，仅用于测试时把窗口搬到指定显示器，不作为功能逻辑。

**M1 实现（2026-11-12）**

- 服务端：`GET /api/lyric?id=<songId>` →
  `POST /weapi/song/lyric?lv=-1&kv=-1&tv=-1&yv=-1&ytv=-1&yrv=-1`，
  返回 `{ok,id,lrc,tlyric,yrc,ytlyric,nolyric,error}`；`CacheTtlSeconds` 给该路径
  30 天磁盘缓存。
- 客户端：歌词窗内置一个取词线程（条件变量 + 单飞），按当前播放的
  `http://127.0.0.1:<port>/s/<id>.mp3` 取 id，切歌即请求。
- LRC 解析：支持 `[mm:ss.xx]` / `[mm:ss.xxx]`、一行多时间戳、`[offset:±ms]`；
  元信息行（作词/作曲/编曲）照常按时间显示。
- 翻译：按时间戳合并，允许 ±100 ms 偏差；只显示当前行的翻译。
- 同步：100 ms 定时器读 `IPC_GETOUTPUTTIME`，二分找当前行，行号变化才重绘。
- 绘制：`DT_CALCRECT` 先量文本高度再垂直居中；主行 20 px，翻译 13 px。
  （`DrawTextW` 不带 `DT_CALCRECT` 时不会回写 rect，直接拿 `.bottom` 排下一行会把它推出屏幕。）
- 无歌词：`nolyric=true` 显示“纯音乐，请欣赏”；解析为空显示“暂无歌词”。

**M2 实现（2026-11-12）**

- 三行布局：上一句 / 当前句 / 下一句，前后句 13 px 灰色单行缩略，当前句 20 px。
- 滚动：换行后 260 ms 三次方缓出，把整块从下方 18 px 推到位；缓出由独立
  16 ms 定时器驱动（约 60 fps），100 ms 同步定时器只负责检测行号变化。
- 逐字：当前行按字符布局，未唱部分用暗色、已唱部分用主题高亮色，字内做
  左到右擦除；进度用 100 ms 同步点 + 墙钟插值。布局按行号/字体/宽度缓存。
- 服务端 `/weapi/song/lyric` 增加 `yv/ytv/yrv`，返回 `yrc/ytlyric`；有 YRC
  时用词级时间，没有时按行长把时长分配到字符（空格权重更低）。
- 双击跳转：`WM_LBUTTONDBLCLK` 按上一句/当前句/下一句的矩形取目标时间，
  调 `IPC_JUMPTOTIME`。窗口类必须带 `CS_DBLCLKS`，否则只收到两次单击。
  实测：双击下一句跳到 `[00:50.66]`。
- 偏移校准：右键菜单「提前 0.2 秒 / 延后 0.2 秒 / 重置」，写入
  `necloud.ini [lyric] offset_ms`（±5000 ms 夹紧）。偏移为正表示歌词提前。

**M3 实现（2026-11-12）**

- 皮肤配色：**与播放列表编辑器同一套**。
  - 经典 `.wsz`：`pledit.txt` 的 `NormalBG / Normal / Current`，原值使用。
  - 现代皮肤：`xml/system-colors.xml` 的
    `wasabi.list.background / wasabi.list.text / wasabi.list.text.current`
    （Winamp Modern 实测 `#1C3D7D / #FFFFFF / #BBD2FF`）。
  - 都没有：`viscolor.txt` 首行当底色，再不行用内置深色。
  - 不做对比度改写：皮肤写什么就用什么，保持和播放列表编辑器一致。
  - 播放列表没有对应项的（上下文行、翻译、页脚）从同一组颜色派生：
    `dim = blend(bg, text, 0.5)`，`translation = blend(text, bg, 0.25)`，
    标题用正文色。
  - 日志：`[lyric] theme source=... bg=... fg=... cur=...`
- 皮肤切换：主窗口子类收 `WM_WA_IPC` + `IPC_SKIN_CHANGED`(3018) →
  `NotifySkinChanged()` 重新读色并重绘。
- Modern 配色切换：注册 Wasabi `SysCallback::SKINCB`，收到
  `COLORTHEMECHANGED`(700) 立即重读，不做轮询。主题名来自
  `api_colorthemes::getGammaSet()`，参数来自 `getGammaForGroup()`
  （服务已合并 `General` 组）。变换按皮肤位图实际走的
  `GammaFilter::filterBitmap` 同通道乘数，而不是 `filterColor` 的 R/B 互换版本。
  实测 Rosemary：播放列表编辑器背景与歌词窗同为 `#8D8283`。
- 字号：`[lyric] font_size`（14..32，默认 20），右键菜单「字号 + / -」每次 ±2；
  正文 = font_size，翻译 = font_size-7（下限 11）。
- 非当前行：上下文行使用 font_size-12（下限 9），与翻译（font_size-7）拉开层级；
  上下文行距 12 px、翻译/块间距 8 px，均为原来的 2 倍。
- 对齐：右键「左对齐」勾选切换，写 `[lyric] align_left`（默认 0=居中）。
  标题固定左对齐；右下角时间显示已移除，歌词区域向下延伸到窗口底部。
- 滚轮：一格滚动一个上下文行高（触控板小幅增量按余数累计）；停止 3 秒后
  220 ms 缓出回到当前行，期间再次滚动会取消回位。
- 滚动后双击：先清零手动偏移，再把目标行设为当前行并压住 300 ms 入场动画，
  跳转后目标行立即居中。
- 首选项：Winamp 首选项 → 插件 → NECloud → 歌词页，可设字体（枚举系统字体）、
  字号、对齐与偏移；字体写入 `[lyric] font_face`，保存后立即重建字体并重绘。
- 字体下拉为 owner-draw，每一项用该字体自身渲染名称；字体名通过
  `config::SetValue/GetValue` 走 UTF-8，避免中文名被 profile API 写成乱码。
- 背景动画：主题色三段纵向渐变 + 左右色调层 + 双层斜向色洗 + 固定光/影 +
  细噪点/斑驳/斜纹；三组柔光缓慢移动，25 fps。设置写
  `[lyric] bg_anim`（0=关，1=流光）与 `bg_intensity`（0..100）。
- 经典皮肤（pledit/viscolor 路径）只画静态渐变，停掉 25 fps 定时器：
  经典皮肤下主窗口是分层窗口，子窗口每帧重绘会触发整窗重组，实测空闲 CPU
  96%；静态后回到约 0%。Modern 皮肤拖动（有 capture 或左键按下）时也暂停动画。
- 动画定时器必须在 `WM_CREATE` 就启动，不能以 `IsWindowVisible(child)` 为启动
  条件：启动时子窗口尚未可见，定时器没建出来，背景就只会在歌词换行时被顺带重绘
  （表现为“跳一行变一次”）。隐藏时只在 `WM_TIMER` 里跳过重绘。
- 位置记忆：可见性写 `[lyric] visible`，拖动结束（`WM_EXITSIZEMOVE`）写矩形；
  实际摆放仍以 Winamp 的 `studio.xnf` 布局为准，两者冲突时以 Winamp 为准。

**多行铺满（2026-11-12）**

- 上下文行数不再固定 1 行：绘制时按客户区高度循环向上/向下铺，直到碰到
  顶/底边界；行高 = `font_size + 2`，随字号变化。
- 每画一行就记录 `{行号, 屏幕矩形}` 到命中表；双击时遍历命中表取行号，
  空白处回退到当前行。实测双击 440×480 窗口 y=380 的行 → `seek 78870 ms`。

- 颜色来源优先级：当前 `.wsz` 的 `pledit.txt` → `viscolor.txt` → 内置深色默认。
- 位置由 Winamp 的 embed 布局管理（见上），不做“跟随主窗口偏移”。
- 定时器精度 100 ms，绘制用双缓冲，避免闪烁。
- 位置同步容差 300 ms；超出视为失步，重新对齐。

#### 6.6 IPC 使用纪律

- 只使用 SDK 头文件中已核对的常量；每个常量在 `sdk-notes.md` 标注出处。
- `WM_COPYDATA` 载荷必须自行分配/释放，接收方不负责释放。
- 所有 IPC 调用加 200 ms 超时保护（`SendMessageTimeout`），防止 Winamp 无响应时卡死调用方。

---

### 7. 测试规范

#### 7.1 对照测试（必须先于实现）

| 用例 | 基准来源 | 判定 |
|---|---|---|
| weapi 加密 | `neapi.mjs` 固定输入输出 | 字节相同 |
| ID3 tag（id=1901371647） | 现有 Node 生成结果 | 字节相同，长度 41 |
| M3U 输出 | `curl /pl.m3u` 抓取结果 | 字节相同（含 BOM） |
| Range 响应 | `_r1/_r2` 已抓取样本 | 状态码/头/长度一致 |
| 直链解析 | `br=320001 / size=10242285` | 完全一致 |

#### 7.2 边界用例

- 0 字节响应、HTML 错误页（<1 KB）、超长文件名、纯英文/纯中文/emoji 歌名。
- `Range: bytes=0-0`、`bytes=-1`、越界、多段（应拒绝或只取首段）。
- 网络中断 30 s 后恢复；CDN 403；cookie 过期。
- 同一首歌并发 4 个请求；播放中切歌 20 次。

#### 7.3 稳定性

- 24 h 连续播放 soak test，观察句柄数、GDI 对象、私有内存是否单调增长。
- Application Verifier 开启后跑完整用例，零 first-chance 异常。
- 卸载插件后重启，确认无残留节点、无残留端口。

#### 7.4 兼容矩阵

| 维度 | 覆盖 |
|---|---|
| 皮肤 | 经典 2.x 皮肤 ×3、Modern 皮肤 ×1 |
| 系统 | Windows 10 x64、Windows 11 x64（WOW64 下运行 32 位） |
| 输出 | `out_ds`、`out_wave` |
| DSP | 默认 DSP、启用 EQ、启用 crossfade |
| 可视化 | MilkDrop 开启 |

---

### 8. 发布与回滚

- 版本号：`主.次.修订`，与 `necloud_version` ini 键一致；插件关于框显示同一版本。
- 安装：只写 `Plugins\`、`%APPDATA%\Winamp\necloud\`、注册表 `HKCU\Software\Classes\necloud`。
- 卸载：删除 DLL 与配置目录，**恢复安装前的 `winamp.ini` 备份**。
- 回滚：安装时把原 `winamp.ini` 备份为 `winamp.ini.bak-necloud`；出问题一键还原并删除 DLL。

---

### 9. 风险登记

| 风险 | 概率 | 影响 | 处置 | 触发条件 |
|---|---|---|---|---|
| 插件崩溃导致 Winamp 崩溃 | 中 | 高 | 全边界 try/catch、无跨边界异常、JSON 容错 | any crash |
| 32/64 位错配 | 中 | 高 | 构建脚本强制 `Win32`，CI 检查 PE 头 | 插件不加载 |
| ML 接口文档残缺 | 高 | 中 | 先做最小节点，靠 C 级观测推进 | 树节点不显示 |
| 音乐服务接口变更 | 高 | 高 | API 收敛 `necore`，运行时降级 + 日志 | 解析失败率上升 |
| 二维码接口已死 | 已确认 | — | 走 WebView2 | — |
| 端口占用/多实例 | 中 | 中 | 固定端口 + 随机回退 | bind 失败 |
| 封面导致 tag 长度漂移 | 中 | 高 | 落盘 + 负缓存 + 单次计算 | 声音异常 |
| WebView2 缺失 | 低 | 中 | 降级为粘贴 cookie | 创建失败 |

---

### 10. 红线（违反即返工）

1. 凭记忆写消息号、结构体字段、导出签名。
2. 没有 golden vector 就宣称「已对齐」。
3. 在 Winamp 主线程做网络、文件大 IO 或 `Sleep`。
4. 让异常穿过 DLL 边界。
5. 复制 GPL 源码而不记录来源与许可证。
6. 把 `[推断]` 写成结论交付。
7. 未经真机验证就标记「已完成」。
8. 修改 `Winamp\` 下的原始文件（除插件目录新增与 ini 备份外）。

---

### 11. 交付物清单

| 阶段 | 交付 |
|---|---|
| M0 | `docs/sdk-notes.md`、空插件 DLL、构建脚本 |
| M1 | 内嵌 HTTP 源、Range/tag 对照测试 |
| M2 | ML 节点、节点生命周期测试 |
| M3 | 登录对话框、DPAPI 会话存储 |
| M4 | tag 生成器、封面缓存 |
| M5 | 歌词窗、皮肤配色解析 |
| M6 | 安装包、卸载与回滚脚本 |
| M7 | `in_necloud.dll`、协议注册 |

---

### 12. 文档维护

- 每完成一个阶段，更新本文件对应章节的「状态」与实测结论。
- 新增事实先进 `sdk-notes.md`，再回写本文。
- 任何「待验」项在验证后必须改为「已验」并附证据路径（截图/日志/抓包文件名）。

---

## M1 内嵌 HTTP 源验收记录

日期：2026-10-29  
插件：`Winamp\Plugins\gen_necloud.dll`  
测试曲：`1901371647`（陈奕迅 - 孤勇者）

### 1. 原生链路

| 环节 | 实现 | 实测 |
|---|---|---|
| weapi 签名 | AES-128-CBC ×2 + RSA-1024 | AES / RSA 输出与 Node 基准逐字节一致 |
| 会话 | 读取整套 cookie（含 `_ntes_nuid`） | `loggedIn=true, vip=110` |
| 直链 | `/weapi/song/enhance/player/url/v1` | `br=320001, size=10242285, type=mp3` |
| 元数据 | `/weapi/v3/song/detail` | `陈奕迅 / 孤勇者 / 孤勇者 / 256s` |
| HTTP 服务 | Winsock，仅 `127.0.0.1` | 端口 `8787` |
| ID3 | `TIT2` UTF-16LE | tag 41 字节，总长 `10242326` |

### 2. HTTP 验收

```
HEAD /s/1901371647.mp3
HTTP/1.1 200 OK
Content-Type: audio/mpeg
Content-Length: 10242326
Accept-Ranges: bytes

GET /s/1901371647.mp3  Range: bytes=0-99
HTTP/1.1 206 Partial Content
Content-Length: 100
Content-Range: bytes 0-99/10242326

前 100 字节：
49 44 33 03 00 00 00 00 00 1F 54 49 54 32 ...
```

连续 3 次 `Range: bytes=0-40`，三次均为 41 字节且 SHA-256 完全一致：
`B17D224535796608589509509813258B90A80EF10E26A8BEA30B1DCFB552F3ED`。

### 3. Winamp 实际播放

通过命令行把 URL 交给已运行的 Winamp 后：

```
MainWindowTitle: 1. 陈奕迅 - 孤勇者 - Winamp
IPC_ISPLAYING: 1
IPC_GETOUTPUTTIME(0): 15461 ms
IPC_GETOUTPUTTIME(2): 256058 ms
IPC_GETINFO(1): 320 kbps
IPC_GETINFO(2): 2 channels
IPC_GETINFO(0): 48 kHz
```

10 次 `IPC_JUMPTOTIME` 随机定位，返回码均为 `0`，700 ms 后位置与目标偏差 `190–304 ms`，播放状态始终为 1。

### 4. 生命周期

`/QUIT` 后：

- `quit` 回调执行；
- `[server] stopped` 写入日志；
- Winamp 进程退出；
- `127.0.0.1:8787` 无 LISTENING 残留。

### 5. 未覆盖

- 未做听感级爆音检测（仅验证 seek 返回码、位置和播放状态）。
- 当前 cookie 为 M1 过渡方案，存于 `%APPDATA%\Winamp\necloud.cookie`，M3 改为 `CryptProtectData`。
- 播放列表行仍显示 URL 展开后的标题，尚不是 M2/M4 的媒体库原生行。

---

## M2 结果：Winamp 原生媒体库节点与歌单播放

### 1. 交付结构

```text
src/ml_necloud/
├─ ml_necloud.cpp       媒体库插件：Unicode 树节点、后台任务、原生播放列表注入
├─ build.bat
├─ ml_probe.cpp         早期的树节点探针，保留作回归工具
└─ build_probe.bat

src/necloud/
├─ netease.cpp          歌单列表、歌单详情、喜欢列表、最近播放
├─ server.cpp           /api/playlists、/pl.m3u?playlist=、?liked=1、?recent=1
└─ tests/playlist_test.cpp
```

部署位置：

```text
Winamp\Plugins\ml_necloud.dll
Winamp\Plugins\gen_necloud.dll
```

### 2. 原生媒体库树

使用 `MLHDR_VER=0x15` 和 Unicode 树 API：

```text
ML_IPC_TREEITEM_ADDW = 0x133
ML_IPC_TREEITEM_DELETE = 0x127
ML_IPC_SENDTOWINAMP = 0x302
```

当前树结构：

```text
NECloud
├─ 我喜欢的音乐
├─ 最近播放
└─ 我的歌单
   ├─ 迷核歌单
   ├─ zombie dreams
   ├─ ...
   └─ 韩丨是几近透明的温柔。
```

实测结果：

| 项 | 结果 |
|---|---|
| 根节点/固定子节点 | 全部创建成功，返回真实树 handle |
| Unicode 标题 | 中文、日文、特殊符号正常显示 |
| 动态歌单 | 57 个（58 个用户歌单中排除喜欢列表） |
| 树总条目 | 78 = 默认 17 + 根节点及 3 个固定子节点 + 57 个歌单 |
| 折叠/展开 | 20 轮后进程存活，树条目仍为 78 |

关键实现点：

- 旧 `ML_IPC_ADDTREEITEM` 把 UTF-8 按系统 ANSI 解释，中文显示为乱码；正式实现改用 `ML_IPC_TREEITEM_ADDW`。
- 节点 ID 由插件固定分配，`ML_MSG_TREE_ONCLICK` 的 `param1` 直接返回该 ID。
- 网络请求和 1774 首大列表解析放在工作线程，树节点更新通过消息窗口 `PostMessage` 回 UI 线程，避免 `quit` 时死锁。

### 3. 音乐服务 API 实测

测试程序：`src/necloud/tests/playlist_test.exe`

```text
ACCOUNT loggedIn=1 user=<userId> nickname=<account> vip=110
PLAYLISTS count=58
LIKED count=1774
RECENT count=100
```

说明：

- `v6/playlist/detail` 的 `tracks` 只返回前 1000 首；已改为读取完整 `trackIds`，再按 500 首一批调用 `v3/song/detail`，喜欢列表完整拿到 1774 首。
- 歌单列表包含 `specialType=5` 的喜欢列表；媒体库的「我的歌单」会排除它，避免与固定「我喜欢的音乐」重复。

### 4. 原生播放列表注入

不使用外挂窗口，也不把 M3U 当单条流。点击歌单后：

1. 后台请求 `/pl.m3u?playlist=<id>` 或 `/pl.m3u?liked=1` / `?recent=1`；
2. 解析 `#EXTINF` 的标题、歌手、时长；
3. 构造 `itemRecordListW`；
4. 通过 `ML_IPC_SENDTOWINAMP` + `ML_TYPE_ITEMRECORDLISTW` + `enqueue=2` 注入 Winamp 原生播放列表。

实测：

| 入口 | 注入条目 | 结果 |
|---|---:|---|
| `zombie dreams` | 16 | 原生播放列表 16 条，开始播放，320 kbps |
| 我喜欢的音乐 | 1774 | 原生播放列表 1774 条，开始播放 |
| 最近播放 | 100 | 原生播放列表 100 条，开始播放 |

播放列表编辑器截图：`docs/pe-native.png`

可见行标题为 `trxxshed - Deceived`、`Brian Eno - By This River (2004 Digital Remaster)` 等，不是 URL。

### 5. 服务端端点

```text
GET /status
GET /api/playlists
GET /pl.m3u?ids=1,2,3
GET /pl.m3u?playlist=<playlistId>
GET /pl.m3u?liked=1
GET /pl.m3u?recent=1
GET /s/<songId>.mp3
```

`/api/playlists` 返回账号昵称、用户 ID 和歌单数组：

```json
{
  "ok": true,
  "nickname": "<account>",
  "userId": <userId>,
  "playlists": [
    {"id": 2084820412, "name": "<account>喜欢的音乐", "trackCount": 1770, "specialType": 5}
  ]
}
```

### 6. 生命周期

- `init` 只创建树节点、消息窗口和工作线程。
- `/QUIT` 实测顺序：`gen_necloud` 停止 HTTP → `ml_necloud` 停止工作线程 → 删除根节点 → 销毁消息窗口。
- 重启后树恢复为默认 17 条 + 插件根节点及 3 个固定子节点（共 21 条），没有上一次运行的残留节点。

### 7. 当前边界

| 项 | 状态 |
|---|---|
| 歌单树刷新 | 启动即加载；每 60 s 检查、TTL 300 s 自动增量同步；双击/Enter 强制刷新（详见 `docs/playlist-sync.md`） |
| 播放列表时长列 | `length` 已改为毫秒；`IPC_WRITEPLAYLIST` 中已播放条目导出正确秒数，未播放条目仍为 `-1`，界面表现未验证 |
| 封面、歌词、登录 UI | 未进入 M2；留到 M3/M4 |
| Cookie 保护 | 仍是 M1 的明文文件，M3 改用 DPAPI |
| 树图标/皮肤资源 | 未加自定义图标，使用 Winamp 默认树样式 |

### 7.1 歌单更新同步（补测，2026-10-29）

- 节点 ID 改为由歌单 ID 稳定派生，增删/改名/重排不会让其它节点换 ID。
- 增量 diff：新增只加节点、删除只删节点、改名走 `ML_IPC_TREEITEM_SETINFOW`；只有顺序变化才重建子树并恢复选中。
- 实测：新增 2 个歌单 → `added=2 reorder=0`；改名 → `renamed=1`；删除 → 节点消失；交换顺序 → `order changed` + 重建；歌单内加歌 → `/pl.m3u` 与原生播放列表立即反映。
- 配置项 `[ml] refresh_seconds`，默认 300，下限 5。

完整日志与复现命令见 `docs/playlist-sync.md`。

### 8. 复现命令

```bat
cmd /c "src\necloud\build.bat"
cmd /c "src\necloud\tests\build_playlist_test.bat"
cmd /c "src\ml_necloud\build.bat"
```

树读取回归：

```powershell
& "$env:windir\SysWOW64\WindowsPowerShell\v1.0\powershell.exe" `
  -NoProfile -ExecutionPolicy Bypass `
  -File "re\tools\tree_probe32.ps1"
```

---

## M3 结果：登录窗口与 DPAPI 会话

> 状态（2026-10-29）：登录窗口、cookie 抓取链路、DPAPI 存储、会话广播刷新均已跑通。
> 唯一未实测的是「用手机真实扫码」这一步，需要用户本人操作，见第 6 节。

### 1. 交付结构

```text
src/necloud/
├─ session.h/.cpp         DPAPI 会话存储（%APPDATA%\Winamp\necloud.session）
├─ login_dialog.h/.cpp    WebView2 登录窗口、cookie 轮询、粘贴降级
├─ gen_necloud.cpp       隐藏窗口、Config 入口、会话变化后重载
└─ build.bat             链接 WebView2LoaderStatic.lib（无需额外 DLL）

src/ml_necloud/
└─ ml_necloud.cpp        新增「登录 / 切换账号」节点 + 会话变化刷新

src/third_party/webview2/ Microsoft.Web.WebView2 1.0.4314.35（仅头文件与 x86 静态库）
```

运行环境：WebView2 Runtime `156.0.4314.50`（已安装）。

### 2. 三个入口

| 入口 | 行为 |
|---|---|
| 媒体库 → NECloud → 登录 / 切换账号（双击/回车） | PostMessage 给 gen 插件打开登录窗口 |
| Winamp 偏好设置 → 插件 → 常规用途 → NECloud → 配置 | 直接打开登录窗口 |
| 登录成功后 | gen 重新加载会话，媒体库广播刷新歌单树 |

### 3. 登录窗口

- 独立 STA 线程 + 原生窗口（`NECloud.LoginWindow`），不阻塞 Winamp UI 线程。
- 内嵌 WebView2，打开 `https://music.163.com/#/login`，直接显示扫码页。
- 每 1.2 s 通过 `ICoreWebView2_2::get_CookieManager` 读取 `music.163.com` 的 cookie；
  出现非空 `MUSIC_U` 即视为登录成功。
- 成功后 `CryptProtectData` 加密落盘 → 广播 `NECloud.SessionChanged` → 自动关窗。
- 6 分钟无操作自动关闭；重复点击只前置已有窗口。
- WebView2 缺失时降级为「系统浏览器登录 + 粘贴 Cookie」窗口。

截图：`docs/login-window.png`（扫码页正常渲染）。

### 4. DPAPI 会话

文件：`%APPDATA%\Winamp\necloud.session`

```text
4E 45 43 53 01 | 01 00 00 00 D0 8C 9D DF ...   (DPAPI blob)
NECS  version  |  CryptProtectData 输出
```

实测：

| 项 | 结果 |
|---|---|
| 明文 `necloud.cookie` 迁移 | 启动时自动加密为会话，随后删除明文 |
| 文件内明文 `MUSIC_U` / `__csrf` | ASCII 与 UTF-16 搜索均为 false |
| 跨进程解密 | `playlist_test.exe` 读取同一会话，`loggedIn=1 user=<userId>` |
| 启动加载 | 日志 `[session] loaded 2960 bytes` + `cookie loaded from encrypted session` |

迁移日志（首次启动）：

```text
23:50:24.719 [session] saved 2960 bytes (encrypted)
23:50:24.719 [netease] migrated plaintext cookie to DPAPI session
23:50:24.719 [netease] cookie loaded from legacy file
```

### 5. 会话变化后的联动

广播测试（外部注册同一消息并广播，等价于登录成功后的动作）：

```text
23:52:29.084 [session] loaded 2960 bytes
23:52:29.085 [necloud] session reloaded after login
23:52:29.085 [ml] session changed, refreshing playlists
23:52:29.415 [ml] playlists ready count=57 added=0 renamed=0 reorder=0
```

cookie 轮询实测：

```text
23:51:53.968 [login] cookie poll ok, visible count=17
```

### 6. 未完成 / 待用户操作

| 项 | 说明 |
|---|---|
| 真实扫码登录 | 需要用户用手机扫码。扫码后应出现 `[login] captured session cookies count=N` 并自动关窗；此路径尚未实跑 |
| 粘贴降级窗口 | 本机 WebView2 正常，降级分支未触发，未验证 |
| 启动时账号校验 | 未额外发一次 `account()` 请求；启动时媒体库立即拉取 `/api/playlists`，失败会在日志中体现，等效校验 |

#### 6.1 已登录后再次打开窗口

登录态只存在 `necloud.session`，日常启动**不会**再提示登录。只有主动点「登录 / 切换账号」
才会打开窗口。

WebView2 使用独立持久化配置（`%APPDATA%\Winamp\webview2`），扫码成功后配置里也会留下
`MUSIC_U`。为避免「一开窗就被旧 cookie 自动关掉、切号失效」，打开窗口时会记录当前会话的
`MUSIC_U` 作为基线：

- 轮询到相同 `MUSIC_U` → 忽略，日志 `[login] same session detected, waiting for account switch`；
- 轮询到不同的 `MUSIC_U`（真的换了账号）→ 正常保存并关窗。

该分支在首次真实扫码之后才会走到，目前尚未实测。

### 7. 生命周期

登录窗口打开时执行 `/QUIT`：

```text
23:53:23.921 [necloud] quit
23:53:23.922 [server] stopped
23:53:24.340 [ml] quit
```

进程 876 ms 内退出；随后系统内 `msedgewebview2.exe` 均属于其它应用（clash-verge / SearchHost），
没有本插件残留的 WebView2 子进程。

`dumpbin /dependents gen_necloud.dll` 只列出系统 DLL（bcrypt / winhttp / ws2_32 / shell32 /
ole32 / user32 / advapi32 / crypt32 / kernel32），**不需要额外部署 WebView2Loader.dll**。

### 8. 复现

```bat
cmd /c "src\necloud\build.bat"
cmd /c "src\ml_necloud\build.bat"
```

部署：

```powershell
Copy-Item "src\necloud\gen_necloud.dll" `
  "Winamp\Plugins\gen_necloud.dll" -Force
Copy-Item "src\ml_necloud\ml_necloud.dll" `
  "Winamp\Plugins\ml_necloud.dll" -Force
```

触发登录：媒体库中双击「登录 / 切换账号」，或偏好设置里点插件配置。

---

## NECloud for Winamp — 待办清单

> 更新：2026-10-30｜依据：`PLUGIN-PLAN.md`、`re-findings.md`、当前源码实测
> 规则：每项完成必须在本文勾选并附证据（日志 / 截图 / 命令输出），未验不得标完成。

### 0. 已完成（对照基线）

| 项 | 证据 |
|---|---|
| M0 SDK 契约 + 空插件 | `docs/sdk-notes.md` |
| M1 内嵌 HTTP 源（Range / ID3 / 端口回退） | `docs/m1-results.md` |
| M2 媒体库节点 + 57 歌单注入 | `docs/m2-results.md` |
| M3 扫码登录 + DPAPI 会话 | `docs/m3-results.md` |
| M4 ID3 + 封面磁盘缓存 + Album Art provider | `album_art_provider.cpp`、`album-art.png` |
| 虚拟列表（1774 行 732 ms → 3.7 ms） | `PLUGIN-PLAN.md` 6.3.1 |
| 2.x 经典皮肤卡顿（自适应 `WS_EX_COMPOSITED`） | `PLUGIN-PLAN.md` 6.3.2 |

### 1. P0 稳定性（1.5 天，先做）

| # | 待办 | 工时 | 验收 |
|---|---|---|---|
| [x] P0-1 | 跨边界异常保护：gen/ml 的 Winamp 回调与后台线程共 14 个入口完成包装 | 0.5 d | 故障注入后 Winamp 不崩，日志见 `[fault] ... injected`；`docs/fix-p0.md` §5 |
| [x] P0-2 | 并发安全：固定 worker 池、单一 socket 释放点、`Stop()` join；`cookie()` 副本加锁；超限 503 | 0.5 d | 3 分钟 32 并发：`206=3184 / 503=3184`，线程 49–51、进程存活；`docs/fix-p0.md` §4.3–4.5 |
| [x] P0-3 | 日志分级 + 2 MB 轮转；播放热路径改 `Debug`；503 日志 5 秒限频 | 0.5 d | 轮转备份 2,097,123 B；3 分钟压测日志增量 1,620 B、`[cover] cached` 新增 0；`docs/fix-p0.md` §4.7 |

### 2. 实施顺序（2026-10-30 调整）

原计划 P1 → P2。调整为：**先 P2-1 配置层，再 P1，最后 P2 其余**。

```
P2-1 共用配置（已完成）
 → P1-1 necloud_cache 128 MB / 7 天（已完成）
 → P1-2 直链 URL 内存缓存（已完成）
 → P2-2 设置对话框 + ML 树入口
 → P2-3 Winamp 首选项页
 → P2-4 / P2-5 音质与码率显示
 → P1-3 CDN If-Range / 连接复用（先 A/B 实测再定）
```

理由：P1 的缓存与网络参数需要运行时开关，先有配置层才不会写死返工；P1 完成后设置页
才有真实可调项；音质涉及 VIP 权限与播放中切档，风险面不同，单独验证。

### 3. P1 资源与网络（1.3 天）

| # | 待办 | 工时 | 验收 |
|---|---|---|---|
| [x] P1-1 | `necloud_cache` 加 128 MB / 7 天上限（与封面共用淘汰逻辑） | 0.3 d | 证据：`docs/fix-p1-1.md`；`tools/cache-limit-test.ps1` 209,715,200 → 134,217,728 B；真机 `max_mb=2` 触发 `oversize=45` 后目录回落 |
| [x] P1-2 | 直链内存缓存（`song_id+level → url`，5 分钟，LRU 256） | 0.5 d | 证据：`docs/fix-p1-2.md`；真机首轮 0/20、回播 5 命中 0 未命中（100%），单元测试 22 项全过 |
| P1-3 | seek 连接复用 / `If-Range`（**先 A/B 实测 CDN 是否支持**，不支持则记入风险表并关闭） | 0.5 d | 抓包连接数 10 → ≤ 2；否则标记“不做” |

### 4. P2 设置页 + 音质（3 天）

| # | 待办 | 工时 | 依赖 |
|---|---|---|---|
| [x] P2-1 | `src/common/config.h/.cpp`：两 DLL 共用配置，硬编码常量改运行时读取，默认值保持现状 | 0.5 d | 证据：`docs/fix-p2-1.md`；`config_test` 38 项全过；`/status` 200、`max_conns=16`、Range 206、20 s 压测错误 0 |
| [x] P2-2 | 设置对话框（缓存 / 播放 / 界面 / 诊断四组）+ ML 树「设置」节点入口 | 1 d | 证据：`docs/fix-p2-2.md`；树节点双击实测、四页截图、保存/取消/钳制/清理/日志级别/刷新定时器/20 次开关与 20 s 压测全过 |
| [x] P2-3 | 注册 Winamp 首选项页（`IPC_ADD_PREFS_DLGW`=1332，`where=1`），树节点用 `IPC_OPENPREFSTOPAGE`=380 直达；经典/现代皮肤均已实测 | 0.5 d | 证据：`docs/fix-p2-3.md`；经典/现代皮肤截图；保存/取消状态栏；`prefs unregistered` |
| P2-4 | 音质：`[playback] quality` 5 档；解析 `privilege.maxBr` + `vipType` 判定可用档；单曲覆盖；播放中切档 | 1 d | P2-1 |
| P2-5 | 码率 / 采样率显示（`ResolvedUrl` 补 `sr`，写回标题或 ATF） | 0.2 d | P2-4 |

### 5. P3 无缝播放 L1（2 天）

| # | 待办 | 工时 | 验收 |
|---|---|---|---|
| P3-1 | `/prefetch?id=&level=` 内部端点：resolve + 预读 2 MB + 保上游连接 | 0.5 d | 日志 `prefetch ready id bytes` |
| P3-2 | `/s/` 命中预取缓冲：先吐缓冲再续传；切歌/暂停/seek/超时取消；`IPC_GET_SHUFFLE=1` 时降级跳过 | 0.5 d | 首字节 < 20 ms；取消无连接泄漏 |
| P3-3 | 设置项（`prefetch` / `prefetch_lead_s=12` / `prefetch_mb=2` / `prefetch_to_disk`）+ 验收 | 1 d | `out_disk.dll` 录 WAV，`ffmpeg silencedetect` 间隙 300–600 ms → < 60 ms |

### 6. P4 功能缺口（3 天）

| # | 待办 | 工时 | 依据 |
|---|---|---|---|
| P4-1 | M5 歌词窗：`WM_MOVING` 调 `SnapAll(0x40DA14)`、锚点 `MonitorFromWindow`、100 ms 取进度、LRC 多时间戳 | 2 d | `PLUGIN-PLAN.md` 6.5、`re-findings.md` |
| P4-2 | 验收 #8：粘贴歌单链接 3 秒内播放 | 0.5 d | 验收表 |
| [x] P4-3 | 歌单自动刷新不打断选中项 / 滚动位置 | 0.3 d | `docs/fix-refresh-preserve.md`；153→154→153 时选中 ID/顶部 ID 不变，行号 22→23→22；选中歌曲删除后 `selected=-1`，不误选；搜索回归 3→1774；`out/p4-3-before.png`、`out/p4-3-after.png` |
| [x] P4-4 | 收藏专辑：`/weapi/album/sublist` 分页 + `/weapi/v1/album/<id>` 曲目 + 原生树节点 | 0.5 d | `docs/fix-albums.md`；342 张、首张 36 首、`/api/albums` 200、Range 206 |
| [x] P4-5 | 收藏专辑懒加载：启动只建占位节点，点击后一次性展开；后续刷新原地更新 | 0.2 d | `docs/fix-albums.md`；启动 1 个占位节点，点击 342 个，二次刷新 `added=0` |
| [x] P4-6 | 「我喜欢的音乐」原生本地搜索：原生 EDIT + 虚拟列表行号映射 + 后台刷新保留过滤 | 0.5 d | `docs/fix-search.md`；1774 → `spiral` 3 → 清空 1774；`SPIRAL` 3、`石` 12、0 结果正常；过滤后双击播放 `track=2 / Spiral Eyes`；刷新 1775→1774 时仍保持 3 行；`out/liked-search-final.png` |
| [x] P4-7 | 在线搜索 V1：媒体库「在线搜索」节点、原生搜索框/按钮/列表/状态栏、`/api/search`、封面/双击播放、serial 丢旧结果、进程内 LRU | 0.8 d | `docs/online-search-v1.md`；`spiral` 200/329 首、中文 `石` 200/330 首、空查询 400、`limit=999` 钳制 100；UI 100 行/329 首、双击播放 LONGMAN《spiral》、无结果 0 行、连续搜索仅 serial=3 生效、重复查询 cache hit、重启正常、无 `[fault]`；实体「搜索」按钮（ID 4）`spiral` 100/329、`WM_KEYDOWN VK_RETURN` `月` 100/331、`WM_GETDLGCODE=4`、输入框搜索后保留；硬件 Enter 未验证 |
| [x] P4-8 | 收藏歌曲 L1：右键收藏/取消收藏、状态栏、`liked_ids` 预取、标题后红心 | 0.4 d | `docs/fix-like-v1.md`；`/api/liked/ids` 1774；收藏 1774→1775、取消→1774；菜单文案随状态切换；状态栏 `已收藏：spiral` / `已取消收藏：spiral`；标题后红色 `♥` 显示/取消即时消失/喜欢视图不显示；无新增 `[fault]`；截图 `out/like-menu.png`、`out/like-menu-unlike.png`、`out/like-heart-online2.png`、`out/like-heart-liked-hidden.png` |
| [x] P4-9 | 每日推荐：`/weapi/v3/discovery/recommend/songs`、`/api/tracks?daily=1`、树节点、快照刷新 | 0.3 d | `docs/fix-daily.md`；`/api/tracks?daily=1` 200/34 首、`/pl.m3u?daily=1` 200；树节点位于「我喜欢的音乐」下方；双击首行播放，列表 34、进度 28411→30431 ms；截图 `out/daily-view.png`；无新增 `[fault]` |
| [x] P4-10 | 私人 FM / 流式歌单：批次取歌、原生列表尾部自动追加、媒体库镜像视图、右键收藏 | 2 d | `docs/fix-private-fm.md`；首批 9（对齐 radio/get 每批约 3 首，避免 10 首时多打一次且丢弃 2 首）、续接 6、阈值 3 首；实测 10→16→22 去重 22/22；636 顺序钩子 FM `pos=4→next=5`、非 FM `-1`；上一首 `5→4`；shuffle=1 跨重启保持；镜像视图 10→16 行、封面正常、收藏 `id=2083285485` 成功并显示红心；`[fault]=0`；2026-11-01 修复 `enqueueFileWithMetaStructW.length` 秒/`itemRecordW.length` 毫秒混用导致的 `7483:20` 等异常时长；新版续接日志 `dur=0`，导出 `Winamp.m3u` 新增项均为 `#EXTINF:-1`；截图 `out/fm-view-v1.png`、`out/fm-view-liked.png`、`out/fm-view-append.png`、`out/private-fm-playlist-final.png`；未做 40 分钟长播与「不喜欢」反馈，视觉截图复核未执行 |
| [x] P4-11 | 「最近播放」数据源修正：`/weapi/play-record/song/list`、按 `playTime` 倒序、`weekData` 回退 | 0.2 d | `docs/fix-recent.md`；修复前取 `allData` 全时段排行；修复后 `count=300`，首行 `Lost It To Trying / Son Lux`，界面 `rows=300`；截图 `out/recent-view-fixed.png`；Winamp 内播放未回写第三方账号的听歌记录（未实现 scrobble） |
| [x] P4-12 | 「我的歌单」细分为「我创建的歌单」/「我收藏的歌单」；媒体库自带「正在播放」替换为插件的当前队列视图 | 0.6 d | `docs/fix-playlists-and-nowplaying.md`；`/api/playlists` 输出 `subscribed`；实测 `created=7 subscribed=50`，树中两组独立展开；`[ml] now playing replaced id=8015 builtin=8001`，`now playing fill rows=16 pos=4`，`oncreateview id=8015`；已知 `INSERTW` 不按 insert-after 生效，替换节点位于一级列表末尾 |

### 6.1 在线搜索 V2（设计中，见 `docs/online-search-v2.md`）

| # | 内容 | 工时 | 状态 |
|---|---|---|---|
| V2-1 | `/api/search?type=`、单曲/专辑/歌单类型按钮、专辑/歌单结果、详情/返回 | 1 d | 已完成：`album` 503 张 / `playlist` 324 个、详情 14/89 首、返回与缓存命中正常；`out/online-search-v2-albums.png` |
| V2-2 | 分页与滚动自动续页、id 去重、serial 丢弃旧页 | 0.5 d | 已完成：单曲 329/329、专辑 503/503、歌单 323/323；尾部修复 `offset=229` 补 29 条；连续搜索仅 `serial=11` 生效；选中第 20 行在 100→200→300→329 全程保持；`out/pagination-secondary-current.png` |
| V2-3 | ~~历史持久化、原生下拉联想、键盘操作~~ | 0 d | 已取消（用户决定不做，2026-10-30） |
| V2-4 | 列头排序、标题/歌手关键词高亮 | 0.5 d | 待开工 |
| V2-5 | 回归、实测表、文档收口 | 0.3 d | 待开工 |

V2-1 封面回归证据（2026-10-30）：DISPLAY1 副屏实机、`CopyFromScreen`
原始截图、`selected=-1` 且未点击行时，单曲 `spiral` 100 行、专辑
`spiral` 100 张、歌单 `夜` 100 个、「我喜欢的音乐」1774 首、自建歌单
「迷核歌单」21 首的可见封面均自动显示；日志无 `cover row missing`、
无新增 `[fault]`。截图：`out/verify-song-covers-secondary.png`、
`out/verify-album-covers-secondary.png`、
`out/verify-playlist-covers-secondary.png`、
`out/verify-liked-playlist-secondary.png`、
`out/verify-custom-playlist-secondary.png`。

约束：不复用 `TrackEntry` 承载专辑/歌单，不改 V1 播放链路；
`type` 缺省 `song`，旧客户端响应保持不变。

### 7. P5 发布形态（1.4 天）

| # | 待办 | 工时 |
|---|---|---|
| P5-1 | `VERSIONINFO` + 版本号统一（`version.h`，替换 `"0.1"` 字符串） | 0.2 d |
| P5-2 | 导出收敛：`/DCJSON_HIDE_SYMBOLS`，`dumpbin /exports` 只剩 1 个导出 | 0.2 d |
| P5-3 | 清理 `Winamp\Plugins\*.bak*`（3 个）+ `install.ps1` / `uninstall.ps1` | 0.5 d |
| P5-4 | 首次启动引导 + 代码签名（可选） | 0.5 d |

### 8. 未闭环的验证（不是开发项，但阻塞“可交付”）

| 项 | 当前等级 | 验证方式 |
|---|---|---|
| 现代皮肤下插件首选项页是否渲染 | 已验证 | `docs/fix-p2-3.md`；`out/prefs-modern.png` |
| CDN 是否支持 keep-alive / `If-Range` | C（未测） | 抓包 A/B |
| 连续播放 1 小时的内存与句柄曲线 | 未测 | 任务管理器 + 日志采样 |
| 验收表第 1/3/4/5/6/10 条 | 部分未验 | 逐条补 `docs/acceptance.md` |

### 9. 明确不做

- 音频分段磁盘缓存（体积/版权/直链时效三重成本，只做直链内存缓存 + 连接复用）
- 随机播放下的多候选预取（Winamp 不暴露 shuffle 顺序）
- 多线程 UI 重构
- M7 输入插件级“真无缝”（5–8 天，等 L1 实测数据再定）

### 10. 排期建议

```
第 1 天   P0-1 → P0-2 → P0-3
第 2 天   P2-1（已完成）→ P1-1 → P1-2
第 3-5 天 P2-2 → P2-3 → P2-4 → P2-5 →（P1-3 先测后定）
第 6-7 天 P3-1 → P3-2 → P3-3
第 8-10 天 P4-1 → P4-2 → P4-3
第 11 天  P5-1 → P5-2 → P5-3
```

---

## NECloud for Winamp — P0 稳定性改造

> 日期：2026-10-30  
> 范围：P0-1 异常边界、P0-2 并发安全、P0-3 日志治理  
> 约束：只改插件源码与构建脚本，不改 `winamp.exe` 和 Winamp 核心 DLL。

### 1. P0-1 异常边界

Winamp 的 C 回调不能允许 C++ 异常越过边界，否则会直接终止宿主进程。现在每个入口都拆成 `*Impl` 实现与只负责 `try/catch` 的薄包装：

| DLL | 入口 |
|---|---|
| `gen_necloud.dll` | `HiddenWndProc`、`Init`、`Config`、`Quit`、`winampGetGeneralPurposePlugin` |
| `ml_necloud.dll` | `ListViewHook`、`ViewWndProc`、`UiWndProc`、`MessageProc`、`Init`、`Quit`、`winampGetMediaLibraryPlugin` |
| 后台线程 | `WorkerMain`、`StallWatchdog` |

失败路径统一写 `[fault] <boundary>: <what>` 到 `necloud.log`，窗口过程返回安全默认值；`UiWndProc` 在异常路径会释放尚未消费的 `UiAction`。worker 遇到单个任务异常后休息 250 ms 继续服务后续任务，不会静默退出线程。

故障注入开关为编译期宏 `NECLOUD_FAULT_INJECT`，只在测试构建中启用：

- `FillView()` 首次调用抛 `std::runtime_error`，由 `UiWndProc` 捕获。
- `ServeSong()` 首次调用抛 `std::runtime_error`，由连接 worker 捕获。

常规构建不定义该宏，注入代码被预处理器完全移除。

### 2. P0-2 并发安全

#### 2.1 连接生命周期

原先每个连接 `detach` 一条线程，`Stop()` 最多等 3 秒后仍可能析构 `HttpServer`，存在 UAF；`HandleClient()` 的提前返回与异常兜底还可能重复关闭同一个 socket。

现在的结构：

- `Start()` 按 `[server] max_conns` 创建固定 worker 池，默认 16 个，范围 2–64。
- `AcceptLoop()` 只负责 accept、限流、设置 10 秒收发超时、入队。
- worker 从队列取 socket，`HandleClient()` 不再负责关闭。
- `ProcessClient()` 是唯一释放点：`UntrackSocket → shutdown → closesocket → 计数递减`。
- `Stop()` 先关闭监听并 join accept 线程，再回收待处理队列、`shutdown` 正在处理的 socket、通知并 join 全部 worker；返回后不会再有 worker 持有 `this`。
- 监听 socket 改为 `std::atomic<SOCKET>`，避免 accept 线程与 `Stop()` 的数据竞争。

#### 2.2 超限 503

超过 `max_conns` 时返回 HTTP 503。Windows 在接收缓冲仍有未读数据时直接 `closesocket` 可能发送 RST，导致客户端收不到 503；因此超限路径改为：

1. 发送 503；
2. `shutdown(SD_SEND)`；
3. 以 250 ms 接收超时排空请求缓冲；
4. 关闭 socket。

503 日志按 5 秒窗口限频，避免压测时刷屏。

#### 2.3 共享状态

- `NeteaseClient::cookie()` 返回锁内副本。
- `SetCookie()`、`cookie()` 以及所有内部读取（`PostWeApi`、`ResolveUrlV1`、歌单写操作）都通过同一把互斥量取快照，不再直接读写 `cookie_`。
- API 缓存和封面缓存的临时文件名加入进程内原子序号，避免并发写出撞同一临时文件。

### 3. P0-3 日志治理

- 级别：`Debug=0 / Info=1 / Warn=2 / Error=3`，由 `[log] level` 控制，默认 `1`。
- 日志句柄常驻，写入由互斥量串行化。
- 2 MiB 上限：写入前按“当前大小 + 本条长度”判断，超限先轮转到 `necloud.log.1`。
- 播放热路径降级：API 缓存命中/写入、封面缓存、Album Art 命中/未命中改为 `Debug`。
- 新增 `NECLOUD_LOG_PATH` 环境变量覆盖日志路径，仅用于独立自测。

### 4. 验证记录

#### 4.1 构建

```powershell
cmd /c "src\necloud\build.bat"
cmd /c "src\ml_necloud\build.bat"
```

结果：两个构建均输出 `BUILD_OK`。

#### 4.2 启动冒烟

- `GET /status`：HTTP 200，账号 `<account>`，`vip=110`。
- 媒体库：57 个歌单，1774 行；日志出现 `listening ... max_conns=16 workers=16`。

#### 4.3 连接上限

```powershell
pwsh -NoProfile -File tools\conn-limit-probe.ps1
```

结果：

```json
{"idle_connections":16,"limited_status":503,"normal_status":200,"limited_was_503":true,"recovered_to_200":true}
```

#### 4.4 同步并发

```powershell
pwsh -NoProfile -File tools\stress-http.ps1 -Workers 32 `
  -RequestsPerWorker 5 -DurationSeconds 10 -SampleSeconds 2 `
  -OutputPath out\stress-sync-smoke2.json
```

结果：`206=64`、`503=64`、网络错误 0，Winamp 全程 `Responding=true`。

#### 4.5 三分钟压测

正式命令：

```powershell
pwsh -NoProfile -File tools\stress-http.ps1 -Workers 32 `
  -RequestsPerWorker 200 -DurationSeconds 180 -SampleSeconds 10 `
  -OutputPath out\stress-p0-3min.json
```

结果文件：`out\stress-p0-3min.json`。

- 用时 `180.2 s`，`206=3184`，`503=3184`，网络错误 0。
- 线程数 49–51（基线 49），句柄 889–1157 波动、结束 969；无单调增长。
- Winamp 全程 `Responding=true`，进程存活。
- 压测期间日志只新增 1620 字节、27 条限流 Warn，`[cover] cached` 新增 0 条。

#### 4.6 故障注入

```powershell
pwsh -NoProfile -File tools\fault-inject-test.ps1
```

结果：UI 边界与连接边界均捕获到注入异常，Winamp 存活且响应正常，脚本最后自动重建并部署干净 DLL。

#### 4.7 日志轮转与分级

独立自测：

```powershell
cmd /c tools\build-log-selftest.bat
$env:NECLOUD_LOG_PATH = "out\log-selftest\necloud.log"
.\tools\log_selftest.exe 20000
```

本次结果：

- 当前日志 `938,437` 字节，`necloud.log.1` 为 `2,097,123` 字节，均未超过 2 MiB。
- `[log] level=3` 时只写 Error：2 次循环共 2 行，Debug/Info/Warn 均为 0 行。

#### 4.8 优雅关闭

用 16 个空闲 TCP 连接占满 worker 后关闭 Winamp：

- `CloseMainWindow()` 返回 `True`，进程在 `2823 ms` 内退出。
- 退出路径完成了 accept join、待处理队列回收、worker socket shutdown 与 worker join。
- 本地连接接收超时设为 3 秒，避免空闲连接把退出拖到旧的 10 秒上限。
- 干净构建重启后再次执行 10 秒同步压测：`206=64`、`503=64`、网络错误 0，`Responding=true`。

### 5. 故障注入结果

命令：

```powershell
pwsh -NoProfile -File tools\fault-inject-test.ps1
```

实测 JSON：

```json
{
  "ui_fault_logged": true,
  "http_fault_logged": true,
  "request_failed_as_expected": true,
  "http_response_bytes": 0,
  "winamp_alive": true,
  "winamp_responding": true,
  "restored_clean_build": true
}
```

对应日志：

```text
[fault] ui wndproc msg=0x8051: injected FillView fault
[fault] client handler: injected ServeSong fault
```

注入请求收到 0 字节响应，说明异常在写出响应前被 worker 边界截获；Winamp 未崩溃。测试结束后已重新构建并部署无 `NECLOUD_FAULT_INJECT` 的干净版本。

### 6. 剩余风险

- `Stop()` 会等待正在执行的 WinHTTP 请求结束；单次网络超时上限为 30 秒，因此退出最坏可能等待约 30 秒，但不会 UAF。
- 日志只保留一个轮转备份（`necloud.log.1`），符合当前 2 MiB 上限设计。
- 三分钟压测验证的是短时稳定性；本次日志速率极低，但一小时长播仍建议在发布前补一次曲线采样。

---

## P1-1 缓存上限与共用淘汰

> 日期：2026-10-30｜状态：已完成并部署

### 1. 目标

- `necloud_cache`（接口响应）从“只按 7 天删”升级为 **128 MB + 7 天** 双约束。
- 封面缓存沿用 **256 MB + 30 天**，与接口缓存共用同一套淘汰实现。
- 写入后按预算回收，不再只在启动时扫一次。

### 2. 实现

新增 `src/common/cache_store.h/.cpp`：

| API | 说明 |
|---|---|
| `PruneDirectory(dir, pattern, max_bytes, max_age_days, min_interval_ms)` | 先删过期文件，再按最后写入时间从旧到新删到预算内 |
| `DirectoryBytes(dir, pattern)` | 只统计不删除，供诊断 |
| `PruneStats` | `ran / bytes_before / bytes_after / files_before / files_after / deleted_expired / deleted_oversize / delete_failed` |

行为约定：

- `max_bytes = 0` 表示不限容量，`max_age_days = 0` 表示不过期。
- 删除失败（文件被占用）计入 `delete_failed`，不中断本轮。
- 进程内 `std::mutex` 串行化，避免两个线程同时遍历删除。
- 节流以目录为键：`min_interval_ms = 60000` 时同一目录 60 秒内只跑一次；
  `0` 强制运行。首次调用不受节流影响。

### 3. 接入

| 位置 | 时机 | 参数 |
|---|---|---|
| `netease.cpp` `CacheDirectory()` | 首次访问缓存目录 | `[cache] max_mb` / `max_age_days`，强制执行 |
| `netease.cpp` `WriteCache()` | 每次成功落盘后 | 同上，60 s 节流 |
| `cover_cache.cpp` `CoverCacheDirectory()` | 首次访问封面目录 | `[cache] cover_max_mb` / `cover_max_age_days`，强制执行 |
| `cover_cache.cpp` `StoreCachedCover()` | 每次写封面后 | 同上，60 s 节流 |

淘汰顺序固定为「过期 → 超容量」，因此过期文件一定先走，容量删除只针对仍在
保留期内但最久未更新的文件。

### 4. 配置

| key | 默认 | 范围 |
|---|---|---|
| `[cache] max_mb` | 128 | 1–8192 |
| `[cache] max_age_days` | 7 | 1–3650 |
| `[cache] cover_max_mb` | 256 | 16–8192 |
| `[cache] cover_max_age_days` | 30 | 1–3650 |

`max_mb` 下限从 8 调到 1：8 MB 高于常见缓存占用，无法用配置验证淘汰；
1 MB 对用户也更合理。

### 5. 验证

#### 5.1 单元级：`tools/cache-limit-test.ps1`

真实写入 200 × 1 MiB 假缓存文件后执行淘汰：

```
api: 209715200 -> 134217728 bytes, files 200 -> 128 (expired=0 oversize=72)
[PASS] api cache <= 128 MiB after prune
[PASS] oldest file removed / newest file kept
[PASS] non-matching file untouched
[PASS] second pass within 60 s is skipped
[PASS] interval 0 forces a pass
[PASS] 5 files older than 7 days deleted
[PASS] 8 MiB budget honoured
CACHE_LIMIT_OK failures=0
```

#### 5.2 端到端：真实插件

把 `[cache] max_mb` 临时改为 2（当时缓存 7.73 MB / 45 个文件），重启 Winamp：

```
11:52:01.602 [cache] api pruned expired=0 oversize=45 failed=0 7730817->0 bytes files=0
cache_bytes=2120 files=1
```

淘汰后新写入的一个歌单缓存文件保留，说明淘汰与写入共存正常。随后把
`max_mb` 改回 128，`/status` 200，缓存继续增长。

#### 5.3 回归

| 项 | 结果 |
|---|---|
| 两个 DLL 编译 | `BUILD_OK`，0 warning / 0 error |
| `/status` | 200 |
| Range 播放 | 206，`content-length: 1024` |
| 20 s / 16 worker | `206=2051`、网络错误 0；线程 43–47，句柄 860–1077，进程存活 |

### 6. 未覆盖

- 60 秒节流窗口内写入量超过预算时会短暂超出，下一轮回收；接口 JSON 与单张封面
  体积都很小，实测未出现明显超限。
- 封面缓存淘汰逻辑由同一函数覆盖，本轮未单独灌满 256 MB（只验证了参数化与
  8 MiB 小预算场景）。

---

## P1-2 直链内存缓存

> 日期：2026-10-30｜状态：已完成并部署

### 1. 目标

同一首歌在同一音质档重复播放时，不再每次调用
`/weapi/song/enhance/player/url/v1`，直接在内存中复用已解析的 CDN 直链：
5 分钟 TTL、LRU 256 条。

### 2. 实现

新增 `src/common/url_cache.h/.cpp`：

```cpp
bool Lookup(song_id, level, ttl_seconds, capacity, Entry* out);
void Store(song_id, level, ttl_seconds, capacity, const Entry& entry);
void Clear();
Stats GetStats();  // hits / misses / entries
```

- 结构：`std::list`（front = 最近使用）+ `unordered_map` 索引，命中后 `splice` 到表头。
- 键：`song_id|level`，音质档不同即不同条目。
- 过期：条目带 `GetTickCount64()` 到期时间，命中时发现过期立即删除并按 miss 计。
- 容量：超过 `capacity` 从表尾淘汰；`capacity=0` 或 `ttl<=0` 完全关闭。
- 并发：单互斥保护，计数器用 `atomic`。
- 失效：`NeteaseClient::SetCookie()` 检测到 cookie 变化时调用 `Clear()`；直链与产生它的
  账号/VIP 绑定，切号后不能复用。

`ResolveUrlV1()` 在发请求前查缓存，成功后写入；命中时直接填
`url/bitrate/size/type/code`，不触碰网络。

### 3. 配置

| key | 默认 | 范围 |
|---|---|---|
| `[playback] url_cache_ttl_seconds` | 300 | 30–3600 |
| `[playback] url_cache_entries` | 256 | 0–4096（0 = 关闭） |

`/status` 新增诊断字段：`resolveHits`、`resolveMisses`、`resolveEntries`、
`resolveHitRate`。

### 4. 验证

#### 4.1 单元测试

```
[PASS] level is part of the key
[PASS] song id is part of the key
[PASS] least recently used evicted / recently used kept
[PASS] duplicate key replaced
[PASS] entry expired after ttl / expired entry dropped from the index
[PASS] ttl=0 disables the cache / capacity=0 disables the cache
URL_CACHE_OK failures=0   (22 项)
```

#### 4.2 真机命中率：`tools/url-cache-test.ps1`

连续解析 20 首，再回播前 5 首（同一音质档）：

```
first_pass hits=0 misses=20
replay hits=5 misses=0 rate=100%
entries=20
URL_CACHE_TEST_OK
```

报告：`out/url-cache-20261030-115617.json`。

#### 4.3 回归

| 项 | 结果 |
|---|---|
| `/status` | 200，新增字段正常输出 |
| Range 播放 | 206，`content-length: 4096`，该请求命中缓存（hits 5→6） |
| 20 s / 16 worker | `206=3184`、网络错误 0；线程 43–50、句柄 1003–1193，进程存活 |
| 编译 | 两个 DLL `BUILD_OK`，0 warning / 0 error |

### 5. 未覆盖

- TTL 过期只在单元测试里用 1 秒验证；真机 5 分钟过期未做长跑（P3 长播时顺带观察）。
- 切号清缓存走代码路径（`SetCookie` → `Clear()`），未做真实账号切换的端到端截图。
- `url_cache_entries` 淘汰在真机只到 20 条，256 上限由单元测试覆盖。

---

## P2-1 共用配置层

> 日期：2026-10-30｜状态：已完成并部署

### 1. 目标

gen_necloud.dll 与 ml_necloud.dll 原先各自用 `GetPrivateProfileIntW` 读
`necloud.ini`，端口、并发数、刷新间隔、缓存参数、音质等常量分散在 6 个文件里。
本项把它们收敛到一份共享实现，默认值与改造前完全一致。

### 2. 改动文件

| 文件 | 改动 |
|---|---|
| `src/common/config.h/.cpp` | 新增：加载、缓存、热重载、原子写 |
| `src/necloud/util.cpp` | 日志级别改读配置 |
| `src/necloud/server.cpp` | 端口、`max_conns`、默认音质改读配置；写端口走 `SetValue` |
| `src/necloud/netease.cpp` | 接口缓存保留天数改读配置 |
| `src/necloud/cover_cache.cpp` | 封面缓存容量/保留天数改读配置 |
| `src/necloud/gen_necloud.cpp` | 启动时 `EnsureFile()` |
| `src/ml_necloud/ml_necloud.cpp` | 端口、刷新间隔、诊断开关、快照天数改读配置；启动 `EnsureFile()` |
| 两个 `build.bat` + 5 个 tests `build_*.bat` | 加入 `config.cpp` |
| `src/necloud/tests/config_test.cpp` | 新增 38 项断言 |

### 3. 键表

路径：`%APPDATA%\Winamp\necloud.ini`（测试可用 `NECLOUD_INI_PATH` 覆盖）。

| section | key | 默认 | 允许范围 | 消费点 |
|---|---|---|---|---|
| server | `port` | 8787 | 0–65535（0=随机） | gen 监听、ml 回连 |
| server | `max_conns` | 16 | 2–64 | worker 池 |
| ml | `refresh_seconds` | 300 | 5–86400 | 歌单树 TTL / 定时器 |
| ml | `stall_probe` | 0 | 0/1 | UI 停顿采样 |
| ml | `uia_opt_out` | 0 | 0/1 | 树视图 UIA |
| ml | `snapshot_max_age_days` | 7 | 1–3650 | ML 快照读取与清理 |
| log | `level` | 1 | 0–3 | 日志过滤 |
| cache | `max_mb` | 128 | 1–8192 | 接口缓存（容量淘汰在 P1-1 落地） |
| cache | `max_age_days` | 7 | 1–3650 | 接口缓存清理 |
| cache | `cover_max_mb` | 256 | 16–8192 | 封面缓存 |
| cache | `cover_max_age_days` | 30 | 1–3650 | 封面缓存 |
| playback | `quality` | exhigh | standard/higher/exhigh/lossless/hires | `/s/` 默认 level |
| playback | `url_cache_ttl_seconds` | 300 | 30–3600 | 直链内存缓存 TTL（P1-2） |
| playback | `url_cache_entries` | 256 | 0–4096（0=关闭） | 直链缓存条数（P1-2） |

未登录时仍强制 `standard`，与改造前一致。

### 4. 实现要点

- 读取：UTF-8（含 BOM）/ UTF-16LE / ANSI 三种编码自动识别；重复键取第一个，与
  Windows Profile API 行为一致。
- 缓存：`Current()` 返回 `shared_ptr<const Settings>`；每次调用比较 ini 的
  大小与最后写入时间，变了就重载，所以两个 DLL 之间不需要显式通知。
- 写入：`Local\NECloud.Ini.Write` 跨进程互斥 + 临时文件 + `MoveFileEx`
  （`REPLACE_EXISTING|WRITE_THROUGH`）原子替换；先写临时文件再改名，不会出现半个 ini。
- 清理：写入时合并重复 `[section]` 段、删除同段内的重复键，保留注释与未知键。
  本机原有 ini 里确实存在重复 `[server]` 段，首次 `SavePort` 后已自动合并。
- 校验：越界/无法解析的值回落到默认值，不抛异常、不影响播放。

### 5. 验证

| 项 | 结果 |
|---|---|
| `config_test.exe` | `CONFIG_TEST_OK failures=0`（38 项） |
| 两个 DLL 编译 | `BUILD_OK`，`warning`/`error` 均为 0 |
| 重新部署后 `/status` | 200，`loggedIn=true`，`vip=110` |
| 日志 | `[server] listening 127.0.0.1:8787 max_conns=16 workers=16` |
| 真实 ini | 启动后 BOM 去除、重复 `[server]` 段合并，98 B，`port=8787` 保留 |
| Range 播放 | `206`，`Content-Range: bytes 0-1023/11306066` |
| 20 s / 16 worker 压测 | `206=2190`、`503=1`、网络错误 0；线程 43–48，句柄 875–1091 后回落，进程存活 |

复现命令：

```powershell
cmd /c "src\necloud\tests\build_config_test.bat"
src\necloud\tests\config_test.exe
pwsh -NoProfile -File tools\stress-http.ps1 -DurationSeconds 20 -Workers 16 -OutputPath out\stress-p2-1-smoke.json
```

### 6. 未覆盖 / 留给后续

1. ~~`cache.max_mb` 只解析未执行容量淘汰~~ —— 已在 P1-1 落地，见 `docs/fix-p1-1.md`。
2. `server.port`、`server.max_conns`、`ml.refresh_seconds` 改动后需重启 Winamp 生效；
   设置页保存时提示“重启生效”。
3. `log.level` 在 `util.cpp` 内有独立缓存，运行中改动需调用 `SetLogLevel()`（P2-2 设置页负责）。
4. 配置变更目前无 UI，只能手改 ini；P2-2 之后由设置对话框写入。

---

## P2-2 原生设置对话框 + 媒体库「设置」节点

> 日期：2026-10-30  
> 范围：`src/ml_necloud/settings_dialog.*`、`src/ml_necloud/ml_necloud.cpp`、`src/common/config.*`  
> 结论：已完成并部署；媒体库根节点下可直接双击「设置」打开四页原生对话框。

### 1. 目标

1. 设置入口放在媒体库一级节点「NECloud」内部，与「我喜欢的音乐」「最近播放」「我的歌单」同级。
2. 使用原生 Win32 控件，不引入 WebView、资源文件或额外运行时。
3. 四组设置：缓存、播放、界面、诊断。
4. 保存只写发生变化的键；取消不修改 ini。
5. 保存后运行中的生成器/媒体库插件立即重载配置。
6. 提供缓存占用显示、立即清理、打开日志、打开配置目录。

### 2. 实现

#### 2.1 媒体库节点

| 项 | 值 |
|---|---|
| 节点 ID | `0x4E430006` (`kSettingsId`) |
| 父节点 | `0x4E430001`（「NECloud」，媒体库一级节点） |
| 标题 | `设置` |
| 子节点 | 无 |
| 打开方式 | 双击或回车；单击只选中 |

实测日志：

```text
[ml] add id=1313013766 parent=1313013761 handle=030C95F8 title=设置
```

节点实际位置截图：`out/settings-p2-2-tree.png`。

#### 2.2 打开链路

```text
媒体库树双击/回车
  -> ML_MSG_TREE_ONCLICK(ML_ACTION_DBLCLICK | ML_ACTION_ENTER)
  -> OpenSettingsFromUi()
  -> ShowSettingsDialog(hwndLibraryParent)

外部自动化入口
  -> RegisterWindowMessageW("NECloud.OpenSettings")
  -> NECloud.MediaLibrary.MessageWindow
  -> OpenSettingsFromUi()
```

#### 2.3 对话框形态

没有使用 `DLGTEMPLATE`/`.rc`，实际实现为：

- `CreateWindowExW` 创建 `NECloud.SettingsWindow`
- `WS_POPUP | WS_CAPTION | WS_SYSMENU`
- `WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT`
- 自建模态循环：`EnableWindow(owner, FALSE)` + `GetMessage` + `IsDialogMessage`
- 系统字体 `NONCLIENTMETRICS.lfMessageFont`
- `Px()` 使用 `GetDpiForSystem` 缩放

这样保持纯原生控件、无资源编译步骤，同时保留 Tab/Esc/默认按钮导航。

#### 2.4 页面容器消息转发

页面容器是普通 `STATIC` + `WS_EX_CONTROLPARENT`。Win32 的 `WM_COMMAND` 只发送给直接父窗口，
因此页内按钮不会自动到达设置对话框。实现中给四个页面安装了 `PageProc`，把
`WM_COMMAND`/`WM_NOTIFY` 转发给设置窗口。

修复前实测：点击「立即清理」状态栏不变。  
修复后实测：状态栏变为 `已清理：接口 0 个 / 封面 0 个`，占用文本刷新。

#### 2.5 配置写入

- 保存时逐键调用 `config::SetValue`，只写发生变化的键。
- 保留注释、未知键、未知 section；合并重复 section；使用临时文件原子替换。
- 写入后 `config::Reload()`、`SetLogLevel()`、广播 `NECloud.ConfigChanged`。
- 若缓存预算/保留期缩小，调用 `PruneDirectory` 立即回收。
- 保存成功后 `ResetRefreshTimer()`，刷新间隔立即重排。

钳制范围：

| 键 | 范围 |
|---|---|
| `[cache] max_mb` | 1–8192 |
| `[cache] max_age_days` | 1–3650 |
| `[cache] cover_max_mb` | 16–8192 |
| `[cache] cover_max_age_days` | 1–3650 |
| `[playback] url_cache_ttl_seconds` | 30–3600 |
| `[playback] url_cache_entries` | 0–4096 |
| `[ml] refresh_seconds` | 5–86400 |
| `[log] level` | 0–3 |

`[server] port/max_conns` 在诊断页只读，标注「重启生效」，本次不在对话框内修改。

### 3. 验证

#### 3.1 构建与部署

```text
src/necloud/build.bat       BUILD_OK
src/ml_necloud/build.bat    BUILD_OK
```

源码 DLL 与 `Winamp/Plugins` 部署副本哈希一致。页面转发修复后仅重新构建并部署
`ml_necloud.dll`。

#### 3.2 节点与入口

- `out/settings-p2-2-tree.png`：显示「设置」位于「NECloud」下，与「我喜欢的音乐」「最近播放」「登录 / 切换账号」「我的歌单」同级。
- 实际鼠标双击「设置」节点后，`FindWindowW("NECloud.SettingsWindow")` 返回有效窗口。
- 截图：`out/settings-p2-2-entry.png`。

#### 3.3 四页 UI

实际点击标签页后逐页截图：

| 页面 | 截图 | 检查 |
|---|---|---|
| 缓存 | `out/settings-p2-2-tab-cache.png` | 四个数值框、微调框、占用文本、清理按钮对齐正常 |
| 播放 | `out/settings-p2-2-tab-playback.png` | 音质下拉、URL TTL/条数、说明文字无重叠 |
| 界面 | `out/settings-p2-2-tab-interface.png` | 刷新间隔、两个复选框、说明文字完整 |
| 诊断 | `out/settings-p2-2-tab-diagnostics.png` | 日志级别、端口、线程、直链统计、两个按钮完整 |

100% DPI 下未见截断；四页控件树均存在且只在当前页可见。

#### 3.4 保存闭环

测试前在 ini 中加入：

```ini
; preserve-me
...
[preserve]
unknown=7
```

通过对话框修改 `cache.max_mb=64`、`playback.quality=lossless`、`log.level=0` 后保存：

- 只新增/修改这三项；
- `; preserve-me` 与 `[preserve] unknown=7` 保留；
- 无 `necloud.ini.tmp.*` 残留；
- 无重复 `[section]`；
- 日志出现：

```text
[config] reloaded from settings dialog
[ml] settings saved
```

#### 3.5 取消闭环

打开对话框，修改缓存上限、音质、日志级别后点击取消：

```text
before=E978CD3E7E3389C9B9956C2FE1AD150E9201FA0724EC98AC0EE2076B96A8561F
after =E978CD3E7E3389C9B9956C2FE1AD150E9201FA0724EC98AC0EE2076B96A8561F
same=True
```

ini 字节级不变。

#### 3.6 钳制

一次保存输入 `0 / 99999` 后，ini 实际值：

```ini
refresh_seconds=86400
max_mb=1
max_age_days=3650
cover_max_mb=16
cover_max_age_days=3650
url_cache_ttl_seconds=30
url_cache_entries=4096
```

证据文件：`out/necloud.ini.clamp-test`（测试后已恢复基线）。

#### 3.7 立即清理

修复页面消息转发后，点击「立即清理」：

```text
before status = 端口与工作线程修改后需重启 Winamp。
after  status = 已清理：接口 0 个 / 封面 0 个
usage         = 当前占用：接口 6.1 MB　封面 21.5 MB（下次写入后自动回收）
```

状态栏和占用文本均刷新。

#### 3.8 日志级别即时生效

设置 `log.level=0` 并保存后，连续两次 Range 请求出现 Debug 日志：

```text
[resolve] hit id=27856088 level=exhigh
[cache] hit /weapi/v3/song/detail ttl=3600
```

证明生成器已即时重载，无需重启。测试后恢复 `level=1`。

#### 3.9 刷新间隔即时生效

设置 `refresh_seconds=5` 并保存：

```text
12:22:24.246 [ml] settings saved
12:22:29.253 [ml] snapshot playlists age=462 complete=0
12:22:29.253 [ml] playlists ready count=57 ...
```

5 秒后触发刷新，证明 `ResetRefreshTimer()` 生效。测试后恢复 `refresh_seconds=300`。

#### 3.10 HTTP / 压测回归

```text
GET /status                          -> 200
Range /s/27856088.mp3 bytes=0-1023   -> 206, Content-Length: 1024
```

20 秒 / 16 worker 压测（`out/stress-p2-2-smoke.json`）：

```text
206 = 3183
503 = 1
network_errors = 0
threads: 39 -> 47
handles: 808 -> 943（5 秒后稳定）
responding = true
```

没有新增 `[fault]`。

#### 3.11 反复开关

20 次打开/关闭设置窗口：

```text
cycles=20
handles: 799 -> 793
threads: 46 -> 43
responding=true
```

无句柄增长，无 `[fault]`，无崩溃。

### 4. 偏差与风险

1. **实现方式偏差**：计划中的 `DLGTEMPLATE + DialogBoxIndirectParamW` 改为
   `CreateWindowExW + 自建模态循环 + IsDialogMessageW`。控件、字体、Tab/Esc 行为仍是系统原生。
2. **模态范围**：对话框打开期间，媒体库 UI 线程在设置消息循环中运行；媒体库消息会排队。
   这是当前设计的可接受行为，但不应在对话框内做长时间阻塞操作。
3. **DPI 覆盖**：当前环境 100% DPI 已实测。150% DPI 未切换系统验证，代码路径使用
   `GetDpiForSystem` + `Px()`，仍需真机高 DPI 截图确认。
4. **打开日志/打开配置目录**：与「立即清理」走同一条页面消息转发路径；本次只对清理按钮做了状态验证，
   两个 ShellExecute 按钮未单独点击验收。
5. **服务参数**：端口与工作线程在诊断页只读，修改仍需重启；如要可编辑，需要新增 `[server]` 写入控件。

### 5. 相关文件

```text
src/ml_necloud/settings_dialog.h
src/ml_necloud/settings_dialog.cpp
src/ml_necloud/ml_necloud.cpp
src/ml_necloud/build.bat
src/common/config.h
src/common/config.cpp
src/necloud/gen_necloud.cpp
tools/settings-dialog-probe.ps1
```

关键截图与报告：

```text
out/settings-p2-2-tree.png
out/settings-p2-2-entry.png
out/settings-p2-2-tab-cache.png
out/settings-p2-2-tab-playback.png
out/settings-p2-2-tab-interface.png
out/settings-p2-2-tab-diagnostics.png
out/stress-p2-2-smoke.json
out/necloud.ini.clamp-test
```

---

## P2-3 Winamp 原生首选项页（2026-10-30）

### 结论

设置页已注册进 Winamp 原生首选项：

```text
Winamp 首选项
└─ 插件
   └─ NECloud
```

媒体库「账号与设置 → 设置」双击会优先直达该页；失败时才回退到原来的独立
`NECloud 设置` 窗口。经典皮肤和现代皮肤均已实测。

### 实现

#### 资源

```text
src/ml_necloud/settings_prefs.h
src/ml_necloud/settings_prefs.rc
```

`IDD_NECLOUD_PREFS=101` 是一个空 `DIALOGEX` 容器，样式为
`DS_CONTROL | WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN`。页面内容仍由
`NECloud.SettingsWindow` 原生子窗口绘制，不引入 WebView。

#### SDK 契约

`settings_dialog.cpp` 使用 Winamp 媒体库 SDK 的 `prefsDlgRecW`：

```text
where=1                        插件分类
dlgID=101                      设置页资源
proc=PrefsPageProc             页面回调
IPC_ADD_PREFS_DLGW=1332        注册
IPC_REMOVE_PREFS_DLG=333       注销
IPC_OPENPREFSTOPAGE=380        从媒体库直达
```

`WM_INITDIALOG` 中创建 410×390 的嵌入面板，并设置
`SettingsState.embedded=true`。嵌入模式的按钮行为：

- 保存：写入配置，保留当前页，状态栏显示「已保存，立即生效。」
- 取消：恢复打开页面时的配置值，状态栏显示「已还原到本次打开时的值。」

#### 生命周期

- `InitImpl()` 调用 `RegisterPreferencesPage(g_instance, hwndWinampParent)`
- `QuitImpl()` 调用 `UnregisterPreferencesPage(hwndWinampParent)`
- 媒体库 `kSettingsId` 双击先调用 `OpenPreferencesPage()`，返回失败才
  调用 `OpenSettingsFromUi()`

#### 构建

`src/ml_necloud/build.bat` 已加入：

```bat
rc /nologo /fo settings_prefs.res settings_prefs.rc
```

`settings_prefs.res` 已加入 cl 链接输入。

### 实测

#### 注册与打开

```text
12:58:48.898 [settings] prefs registered result=0 dlg=101
12:59:17.627 [settings] prefs page created panel=001A01C2 size=410x390
12:59:17.638 [settings] prefs open requested
```

#### 保存与取消

```text
after_save=已保存，立即生效。
after_cancel=已还原到本次打开时的值。
prefs_still_open=True
```

#### 注销

正常关闭 Winamp 后：

```text
12:58:28.117 [server] stopped
12:58:28.119 [ml] quit
12:58:28.119 [settings] prefs unregistered
12:58:28.119 [art] provider unregistered
```

#### 截图

```text
out/prefs-classic-after-rebuild.png   经典皮肤，最终 DLL
out/prefs-modern.png                  现代皮肤 Winamp Modern
out/prefs-necloud-playback.png        播放页签
```

### 缺口

- 未验证 4K / 200% 缩放下 Winamp 首选项内容区的极端尺寸；当前按 Winamp
  内容区物理像素固定上限 410×390，避免 DPI 二次缩放溢出。
- 未做键盘全流程遍历测试；保存/取消和页签切换已手工验证。

---

## 收藏专辑接入（2026-10-30）

### 结论

音乐平台收藏专辑可以抓取，且已接入原生媒体库：

```text
NECloud
├─ 我喜欢的音乐
├─ 最近播放
├─ 我的歌单
├─ 收藏的专辑
   ├─ 专辑 A
   └─ ...
└─ 账号与设置
   ├─ 登录 / 切换账号
   └─ 设置
```

账号分组固定为一级列表最后一项；收藏专辑增删只影响其子节点，不改变账号分组位置。

### 实测 API

#### 收藏专辑列表

```text
POST /weapi/album/sublist
{"limit":100,"offset":0,"total":true,"csrf_token":""}
```

真实响应顶层字段：

```text
data[]  专辑数组
count   收藏总数
hasMore 是否还有下一页
code    200
```

当前账号实测：`count=342`，`limit=100` 分页拉取完成。

专辑字段：`id`、`name`、`picUrl`、`size`、`artists[].name`。

#### 专辑详情

```text
POST /weapi/v1/album/<albumId>
{"id":<albumId>,"csrf_token":""}
```

返回 `album` 与 `songs[]`。首张实测专辑 `Wanderstop FM`：

```text
id=264417545 size=36 songs=36
```

### 实现

- `NeteaseClient::FavoriteAlbums()`：100 条/页，最多 50 页，按 `hasMore` 与
  `count` 终止，按专辑 ID 去重。
- `NeteaseClient::AlbumDetail()`：解析 `songs[]`，缺失专辑名/封面时用
  `album` 对象补齐。
- HTTP 路由：
  - `GET /api/albums`
  - `GET /api/tracks?album=<albumId>`
  - `GET /pl.m3u?album=<albumId>`
- 媒体库节点：
  - `kAlbumsId=0x4E430008`
  - 专辑子节点 ID 从 `0x4E500000` 派生，避开歌单 ID 区间。
- 刷新沿用 stale-while-revalidate：`v1|albums` 快照 + [ml] `refresh_seconds`。
- 单曲封面继续走歌曲的 `al.picUrl` / `album.picUrl` 与现有封面缓存。

### 验收

- `GET /api/albums`：HTTP 200，`ok=true`，`count=342`。
- `GET /api/tracks?album=264417545`：HTTP 200，`tracks=36`。
- `GET /pl.m3u?album=264417545`：HTTP 200，36 条流。
- 单曲 HEAD：200，`Content-Length=982361`，`audio/mpeg`。
- Range：`bytes=0-1023` 返回 206。
- 原生树：`收藏的专辑` 下有 342 个子节点；单击 `Wanderstop FM` 后右侧列表
  36 行，日志 `tracks ready ... count=36`；截图 `out/albums-tree-pw2.png`。
- 日志无 `[fault]`，`/api/tracks?liked=1` 仍为 1774 首，`recent=1` 仍为 100 首。

### 已知代价

首次把 342 个专辑节点写入 Winamp 原生树约 3.5 秒（`ui action type=2 slow
ms=3527.6`）。这是逐项 `ML_IPC_TREEITEM_ADDW` 的同步开销；后续刷新顺序不变时
只原地更新，不再重建。该启动开销已由下节的点击懒加载移出启动路径。

### 懒加载（2026-10-30 完成）

收藏专辑已从“启动即建 342 个节点”改为“启动只建一个占位节点，点击后展开”：

```text
NECloud
└─ 收藏的专辑
   └─ （342 张专辑，点击展开）
```

实现状态：

- `g_album_entries`：保存最近一次 `/api/albums` 的完整结果。
- `g_albums_materialized`：是否已把专辑节点写进原生树。
- `kAlbumPlaceholderId=0x4E43F002`：占位节点 ID。
- `ApplyAlbums()` 在未展开时只更新占位标题，不创建 342 个子节点。
- 点击「收藏的专辑」父节点或占位节点时调用 `MaterializeAlbums()`。
- 已展开后再次刷新走原有原地 diff，不重建整棵子树。
- 退出时清空 `g_album_entries`、`g_albums_materialized` 和占位句柄。

#### 实测

启动只缓存：

```text
12:58:49.878 [ml] add id=1313075202 parent=1313013768 handle=0301D9E0 title=（342 张专辑，点击展开）
12:58:49.878 [ml] albums cached count=342 materialized=0 cached=1 complete=1
```

点击展开：

```text
12:59:01.418 [ml] tree click id=1313075202 action=2
12:59:05.903 [ml] albums ready count=342 added=342 renamed=0 reorder=0 cached=1 complete=1
12:59:05.903 [ml] albums materialized count=342
```

展开后原生树实测 342 个直接子节点，占位节点为 0。

后续刷新：

```text
13:00:07.684 [ml] tree click id=1313013768 action=2
13:00:07.686 [ml] snapshot albums age=110 complete=0
13:00:07.686 [ml] albums ready count=342 added=0 renamed=0 reorder=0 cached=1 complete=0
13:00:07.945 [ml] albums ready count=342 added=0 renamed=0 reorder=0 cached=0 complete=1
```

#### 截图

```text
out/albums-lazy-placeholder-final.png   展开父节点后的单个占位节点
out/albums-expanded-342-final.png       点击后 342 个专辑节点
```

#### 剩余成本

首次点击展开仍是一次性同步插入 342 个节点，本次实测约 4.5 秒
（`12:59:01.418 → 12:59:05.903`）。启动阶段和后续刷新已不再承担这笔开销；
若需要把首次展开也做到无感，应改为定时器分批插入并显示展开进度。

---

## 每日推荐接入（2026-10-30）

### 目标

在媒体库「NECloud」一级节点下新增「每日推荐」，复用现有原生歌曲视图与播放链路：

- 不新增独立窗口、不引入 WebView；
- 不复制歌曲列表逻辑；
- 不加新的播放地址协议，仍然走 `/s/<songId>.mp3`；
- 打开节点时优先显示快照，再刷新当日推荐。

### 接口

服务端：

```text
POST /weapi/v3/discovery/recommend/songs
body: {"csrf_token":""}
response: data.dailySongs[]
```

该接口按账号每天生成，客户端显式传 `allow_cache=false`，避免命中 5 分钟通用
`weapi` 缓存后跨天不更新。

本地 server 复用现有路由，不新增端点：

```text
GET /api/tracks?daily=1
GET /pl.m3u?daily=1
```

### 改动

| 文件 | 改动 |
|---|---|
| `src/necloud/netease.h/.cpp` | 新增 `NeteaseClient::DailySongs()`，解析 `data.dailySongs` |
| `src/necloud/server.h/.cpp` | `ServeTracks` / `ServePlaylist` 增加 `daily` 分支；`/help` 补两行 |
| `src/ml_necloud/ml_necloud.cpp` | 新增 `kDailyId=0x4E43000A`、`g_daily`；加入 `IsTrackNode` / `TracksQuery`；树节点放在「我喜欢的音乐」之后、「最近播放」之前；双击调用 `RequestOpen(L"daily=1")` |

节点顺序：

```text
在线搜索
我喜欢的音乐
每日推荐
最近播放
我的歌单
收藏的专辑
账号与设置
```

### 缓存行为

插件侧沿用 `tracks` 快照：

```text
necloud_mlcache/v1|tracks|daily=1
```

- 打开视图先读旧快照并立即渲染；
- 快照年龄超过 `kTrackRefreshSeconds=60` 或双击激活时 `force=true`；
- 后台重新请求 `/api/tracks?daily=1`，成功后覆盖快照；
- 网络失败时保留旧快照，不清空列表；
- `snapshot_max_age_days` 仍由全局配置控制（默认 7 天）。

### 实测

环境：Winamp 5.666 x86，已登录账号 `<account>`，VIP 110。

接口：

```text
GET /api/tracks?daily=1  -> 200, 1198 ms, 34 首
GET /pl.m3u?daily=1      -> 200, 2876 bytes
```

首行样本：

```text
3447995822  The Avalanches/Loaded Honey - I Give Everything I Have 2 U
3455336140  Maurizio Pollini/Frédéric Chopin - Nocturne No. 8 In D Flat, Op. 27 No. 2
26458010    Jon Hopkins - We Disappear
```

界面：

- 树节点 `每日推荐` 位于「我喜欢的音乐」下方，截图 `out/daily-view.png`；
- 点击后日志：

```text
view created item=1313013770 ms=9.4
fill view item=1313013770 rows=34 total=34 ms=2.8
tracks ready item=1313013770 count=34 changed=1 cached=0 complete=1
```

- 双击第一行播放：

```text
Winamp 标题：1. The Avalanches/Loaded Honey - I Give Everything I Have 2 U - Winamp
IPC_GETLISTLENGTH = 34
IPC_GETLISTPOS = 0
IPC_GETOUTPUTTIME(playing) = 1
输出位置 28411 ms -> 29421 ms -> 30431 ms
```

说明：双击歌曲行会一次性把 34 首每日推荐装入原生播放列表并从该行开始播放，
与「我喜欢的音乐」行为一致。

- 双击树节点「每日推荐」：同样把 34 首装入原生播放列表并从第 1 首开始播放，
  日志 `send 34 streams result=0`。
- 再次打开已存在的视图时，快照先回显、随后后台刷新：

```text
snapshot tracks item=1313013770 count=34 age=171 complete=0
tracks ready item=1313013770 count=34 changed=0 cached=1 complete=0 ms=0.0
snapshot store tracks item=1313013770 count=34
tracks ready item=1313013770 count=34 changed=1 cached=0 complete=1 ms=1.7
```

### 已知边界

- 未登录时接口返回失败，视图提示错误；登录/切换账号后，现有刷新逻辑会对
  `IsTrackNode` 的当前节点执行 `RequestTracks(..., true)`，每日推荐会自动重拉。
- 每日推荐中的歌曲若已收藏，标题后红心由现有 `liked_ids` 逻辑显示；
  本次实测的 34 首与当前 1774 首收藏无交集，因此未产生红心截图。
- 跨天刷新依赖插件快照 60 秒刷新窗口；若 Winamp 整天不关且不重新打开节点，
  列表不会自动跨天变化（与现有歌单刷新策略一致）。

### 回滚

删除 `kDailyId` 节点及 `TracksQuery` / `IsTrackNode` 分支即可；服务端 `daily`
参数为纯增量，不影响其他查询。

---

## 收藏歌曲 L1（2026-10-30）

### 范围

第一版只做「单曲红心」：

- 列表右键：`收藏到「我喜欢的音乐」` / `取消收藏`
- 状态栏反馈：`已收藏：<歌名>` / `已取消收藏：<歌名>`
- 标题后行内红心：已收藏显示 `♥`，`我喜欢的音乐` 视图内不显示
- 启动时后台预取 `liked_ids`，右键菜单据此显示正确文案
- 不改变「我喜欢的音乐」列表刷新策略

### 接口

本地 server 新增两个只绑定 `127.0.0.1` 的端点：

```text
GET /api/liked/ids
→ {"ok":true,"ids":[123,...]}

GET /api/like?id=<songId>&like=1|0
→ {"ok":true,"liked":true}
→ {"ok":false,"error":"not logged in"}
```

`/api/liked/ids` 与「我喜欢的音乐」详情都绕过 5 分钟磁盘缓存
（`allow_cache=false`），避免收藏后短时间内读到旧列表。

服务端：

```text
POST /weapi/song/like
{ trackId, like: "true"|"false", csrf_token }
```

CSRF 从当前会话 cookie 的 `__csrf` 取值，复用现有 weapi 加密与 cookie。

### 插件侧

- 全局 `std::set<long long> g_liked_ids`，只在 UI 线程读写；
- `CreateView` 首次触发 `liked_ids` 后台任务，失败后下次建视图重试；
- 打开「我喜欢的音乐」时，用完整曲目列表覆盖本地集合；
- 右键菜单在 `ListViewHookImpl` 处理 `WM_CONTEXTMENU`，
  用 `ListView_HitTest` 定位行；专辑/歌单结果行不显示该菜单；
- 成功后按 id 重绘对应行并更新状态栏；失败回滚并显示原因
  （`not logged in` 显示为「未登录」）；
- 登录变更时清空集合并重新预取。

### 行内红心

- 位置：`标题` 列（子项 2）文字右侧 4 px，垂直居中，颜色 `RGB(214,48,48)`；
- 实现：`NM_CUSTOMDRAW` 的 `CDDS_ITEMPOSTPAINT | CDDS_SUBITEM` 阶段
  在默认文字绘制完成后补画 `♥`，不改标题文本，不影响排序/高亮/复制；
- 跳过条件：`view->item == kLikedId`（我喜欢的音乐），
  以及专辑/歌单实体行；
- `liked_ids` 预取完成、收藏/取消成功、登录变更时都会重绘列表，
  红心即时出现/消失；
- 标题过长被省略时，红心只在剩余宽度足够时绘制，避免压到相邻列。

### 实测（2026-10-30）

环境：Winamp 5.666 / 经典 2.x 皮肤 / 已登录账号 / 1787 首喜欢。

| 项目 | 结果 |
|---|---|
| `/api/liked/ids` | 200，`count=1774` |
| 收藏单曲 `2057696725` | `ok=true`，count 1774 → 1775，包含该 id |
| 取消收藏 | `ok=true`，count 1775 → 1774，不包含该 id |
| 右键菜单（未收藏） | 显示 `收藏到「我喜欢的音乐」`，截图 `out/like-menu.png` |
| 菜单执行收藏 | 日志 `like request → like ok → like applied`，状态栏 `已收藏：spiral` |
| 再次右键 | 文案变为 `取消收藏`，截图 `out/like-menu-unlike.png` |
| 菜单执行取消 | 状态栏 `已取消收藏：spiral`，接口回到 1774 |
| 搜索列表红心 | 已收藏歌曲标题后显示红色 `♥`，未收藏行不显示 |
| 取消收藏即时反馈 | 红心随 `like applied` 立即消失，无需刷新 |
| 我喜欢的音乐 | 1774 行全部不显示红心（截图 `out/like-heart-liked-hidden.png`） |
| 预取日志 | `liked ids ready/applied count=1774` |
| 日志 | 无新增 `[fault]` |

### 已知限制（后续版本）

- 喜欢列表内取消收藏后，行不会立即消失，等下次刷新才移除；
- 多选批量收藏未实现；
- 本地 `/api/like` 仍是 GET（仅监听 127.0.0.1，与现有 `/pl.m3u` 一致），
  后续可改为 POST。

---

## 「最近播放」数据源修复（2026-10-30）

### 1. 问题

原实现调用 `/weapi/v1/play/record`，并且先解析 `allData`、找不到才用
`weekData`。`allData` 是**所有时间**的听歌排行（按播放次数），所以「最近播放」
显示成了全时段排行，与节点语义不符。

### 2. 修复

改用音乐平台「最近播放歌曲」接口（对照工作区参考实现
`re/refs/NeteaseCloudMusicApi-4.32.0.tgz` 的 `module/record_recent_song.js`）：

```text
POST /weapi/play-record/song/list
body: {"limit":100,"csrf_token":""}
```

响应结构（实测）：

```json
{"code":200,"data":{"total":300,"list":[
  {"resourceId":"27856088","playTime":1793205379134,"resourceType":"SONG",
   "data":{"id":27856088,"name":"Lost It To Trying","ar":[...],"al":{...}}}
]}}
```

解析规则：

- 兼容 `data.list` / `list` / `data` 数组；
- 每项取 `song` / `songInfo` / `resource` / `data` 作为歌曲对象；
- 过滤 `resourceType != "SONG"`；
- 按 `playTime` 毫秒时间戳倒序（不依赖服务端顺序）。

回退：接口失败时改用 `/weapi/v1/play/record` 的 `weekData`
（近 7 天排行），不再是 `allData`。

缓存：`/weapi/play-record/song/list` 命中本地 API 缓存 60 s。

### 3. 实测

```text
[netease] recent source=play-record count=300
GET /api/tracks?recent=1 -> 200, 300 首
```

首行对照（修复前为全时段排行，Da Capo / C418 等常驻前列）：

```text
27856088   Lost It To Trying            Son Lux
4438699    Yesterday and Today          Yes
455345541  我会不会又睡到下午了         DSPS
1385613891 Lamb                         Iglooghost/Kai Whiston/BABii
2753319081 DOGS † VETEMENTS SS26 SHOW    Anyma/Chris Avantgarde/vetements
```

界面：`out/recent-view-fixed.png`，状态栏「共 300 首」，顺序与 `playTime` 一致。

### 4. 边界

| 项 | 说明 |
|---|---|
| 记录来源 | 只包含音乐平台账号记录的播放；通过本插件 `/s/<id>` 的播放目前不会回写听歌记录 |
| 重复项 | 同一首歌多次播放会出现多行（按播放事件，不是去重歌单） |
| 数量 | 接口返回 300 条（`total=300`），`limit` 参数实测未收窄 |
| 时间显示 | 视图暂不显示 `playTime`，仅按时间倒序 |

---

## 「我喜欢的音乐」原生搜索（2026-10-30）

### 结论

已在不引入 WebView、不修改 `gen_ml` 的前提下，给「我喜欢的音乐」右侧原生视图
增加本地过滤搜索：

```text
┌──────────────────────────────────────────┐
│ [在我喜欢的音乐中搜索…]                  │
├──────────────────────────────────────────┤
│ 封面 | # | 标题 | 歌手 | 专辑 | 时长     │
├──────────────────────────────────────────┤
│ 找到 3 首 / 共 1774 首                   │
└──────────────────────────────────────────┘
```

首版只作用于 `kLikedId`，不请求音乐平台搜索 API，完全使用当前已加载的
`ViewState::tracks` 做本地过滤。

### 实现

#### 控件

- 搜索框：原生 `EDIT`，控件 ID `2`，`EM_SETCUEBANNER` 提示
  `在我喜欢的音乐中搜索…`。
- 列表：继续使用 `NECloud.MLView` + `SysListView32`，保留
  `LVS_OWNERDATA` 虚拟列表。
- 状态栏：原生 `STATIC`，显示 `找到 N 首 / 共 M 首`；空查询显示 `共 M 首`。
- 输入后 120 ms 防抖，通过 `EN_CHANGE -> WM_TIMER -> ApplyFilter()` 执行。
- 清空搜索框立即恢复全部歌曲；无结果时列表为空，不弹 MessageBox。

#### 过滤规则

`MatchFilter()` 将歌曲名、歌手、专辑拼成搜索文本：

```text
name + "\n" + artist + "\n" + album
```

规则：

- 不区分大小写（`towlower`）；
- 中文直接按 UTF-16 子串匹配；
- 多个空格分隔的关键词采用 AND 逻辑，每个词都必须出现；
- 空查询返回全部歌曲。

1774 首本地过滤实测约 2–4 ms，不需要工作线程。

#### 行号映射

这是本次改动的核心，避免过滤后播错歌、封面错位：

```cpp
std::vector<size_t> visible_indices;  // 列表行 -> tracks 原始索引
```

- `LVN_GETDISPINFOW/A`：先用 `TrackIndexAtRow()` 转回 `tracks` 索引。
- `PlayTrackAt()`：列表行只作为可见播放列表位置；歌曲身份从
  `visible_indices[row]` 获取。
- 过滤状态下发送给 Winamp 的播放列表只包含当前可见歌曲，因此
  `IPC_SETPLAYLISTPOS` 与过滤后的行号一致。
- 封面请求：`RequestCoversRange()` 和 `RequestVisibleCovers()` 均按可见行
  映射到原始歌曲索引。
- `row_by_id` 保存的是“歌曲 ID -> 当前可见行”，封面异步返回时只重绘当前
  可见行。
- `#` 列继续显示歌曲在完整列表中的原始序号，不随过滤跳变。

#### 后台刷新

`FillView()` 每次都会重新应用 `view->filter`：

- 后台 `TracksReady` 更新 `tracks` 后不会清空搜索框；
- 选中项按歌曲 ID 恢复，而不是按旧行号；
- 顶部可见行在可能时保留，否则回到第 0 行。

### 实测

环境：Winamp 5.666 / 经典 2.x 皮肤 / 当前登录账号。

#### 基础过滤

| 操作 | 结果 |
|---|---|
| 初始 | `1774` 行，状态 `共 1774 首` |
| `spiral` | `3` 行，`找到 3 首 / 共 1774 首` |
| `SPIRAL` | `3` 行，验证大小写不敏感 |
| `石` | `12` 行，验证中文匹配 |
| `zzzzzz` | `0` 行，`找到 0 首 / 共 1774 首` |
| 清空 | 恢复 `1774` 行 |

截图：

```text
out/liked-search-final.png
out/liked-search-clear-final.png
```

#### 过滤后播放

过滤 `spiral` 后双击第一行：

```text
[ml] play view item=1313013762 row=0 track=2
```

Winamp 主窗口标题：

```text
1. Bedouin/Pattern Drama - Spiral Eyes - Winamp
```

`track=2` 是原始 `tracks[2]`，对应过滤前第 3 行 `Spiral Eyes`；没有播放
过滤后行号 `0` 对应的原始第一首。

#### 后台刷新

为验证“列表确实发生变化”时不丢过滤词，临时向 liked 快照追加一首
`ZzzRefreshProbe`，再双击「我喜欢的音乐」强制刷新：

```text
[ml] fill view item=1313013762 rows=3 total=1775 ms=2.0
[ml] tracks ready item=1313013762 count=1775 changed=1 cached=1 complete=1
[ml] snapshot store tracks item=1313013762 count=1774
[ml] fill view item=1313013762 rows=3 total=1774 ms=2.1
[ml] tracks ready item=1313013762 count=1774 changed=1 cached=0 complete=1
```

两次 `FillView` 都保持 `rows=3`，搜索框仍为 `spiral`。随后服务器响应覆盖
临时快照，确认 `ZzzRefreshProbe` 已不存在。

#### 稳定性

- 关闭/重启 Winamp 后搜索框、列表、状态栏正常重建。
- 日志未出现新增 `[fault]`。
- 过滤后封面异步返回正常，截图中的 3 张封面与 3 行结果对应。

### 产物

```text
src/ml_necloud/ml_necloud.cpp
Winamp/Plugins/ml_necloud.dll    379392 bytes
tools/necloud-search-probe.ps1   界面过滤/计数/双击探针
tools/winamp-tree.ps1            修正 5.666 媒体库树查找路径
out/liked-search-final.png
```

### 已知限制

- 首版只覆盖「我喜欢的音乐」；歌单、最近播放、收藏专辑尚未加搜索框。
- 仅子串匹配，暂不支持拼音、首字母、模糊拼写或排序权重。
- 搜索不联网，因此不会出现云端补充结果。
- 本机 `Skins` 目录只有 `.wsz` 经典皮肤，没有 `.wal` 现代皮肤；
  现代皮肤布局未复测。本次用户目标为 2.x 经典皮肤。

---

## 曲目刷新保持选中项与滚动位置（P4-3）

### 结论

`TracksReady` 重建列表时不再按旧行号恢复，而是同时按歌曲 ID 恢复：

- 当前选中歌曲；
- 当前顶部歌曲；
- 选中项当时是否在可视区域。

这样列表在上方插入/删除歌曲时，选中项和视口会跟着同一首歌移动，而不是
跳到“同一个行号”的其它歌曲。

如果选中歌曲已被删除，会清除选择，不会误选补到该行号的另一首歌。

### 实现

位置：`src/ml_necloud/ml_necloud.cpp` 的 `ApplyPlaylists()` / `TracksReady`。

刷新前记录：

```text
top             = 当前顶部可见行
selected        = 当前选中行
top_track_id    = visible_indices[top] -> tracks[...] -> id
selected_track_id = visible_indices[selected] -> tracks[...] -> id
selected_was_visible = selected 是否位于 top..top+page 之间
```

刷新后：

1. `FillView()` 重新建立 `visible_indices` 和 `row_by_id`。
2. 清除旧 `LVIS_SELECTED | LVIS_FOCUSED`，避免行号复用造成误选。
3. 按 `selected_track_id` 查找新行并恢复选择。
4. 按 `top_track_id` 查找新行并恢复顶部位置。
5. 只有选中项原先可见时才额外 `EnsureVisible`，避免无意义抢滚动。
6. 找不到选中歌曲时保持无选择。

新增诊断日志：

```text
[ml] tracks preserve item=... top_row=... selected_row=...
     top_id=... selected_id=... selected_visible=...
```

### 实测

环境：Winamp 5.666 / 经典 2.x 皮肤 / 歌单「老北京中文说唱」153 首。

#### 上方插入后恢复

先选中第 23 行「生活」：

```text
count=153 top=13 selected=22
```

临时向歌单快照开头注入一首 `ZzzSelectionProbe`，强制刷新。

缓存结果先变成 154 首：

```text
[ml] fill view item=1313439270 rows=154 total=154
[ml] tracks preserve item=1313439270 top_row=15 selected_row=23
     top_id=1835785217 selected_id=2015358376 selected_visible=1
[ml] tracks ready item=1313439270 count=154 changed=1 cached=1 complete=0
```

服务器返回恢复 153 首：

```text
[ml] snapshot store tracks item=1313439270 count=153
[ml] fill view item=1313439270 rows=153 total=153
[ml] tracks preserve item=1313439270 top_row=14 selected_row=22
     top_id=1835785217 selected_id=2015358376 selected_visible=1
[ml] tracks ready item=1313439270 count=153 changed=1 cached=0 complete=1
```

两次刷新中 `selected_id` 和 `top_id` 不变，行号随插入/删除同步偏移。

#### 选中歌曲被删除

从快照中删除 `selected_id=2015358376` 后强制刷新：

```text
[ml] tracks preserve item=1313439270 top_row=14 selected_row=-1
     top_id=1835785217 selected_id=2015358376 selected_visible=1
[ml] tracks ready item=1313439270 count=152 changed=1 cached=1 complete=0
[ml] tracks preserve item=1313439270 top_row=14 selected_row=-1
     top_id=1835785217 selected_id=0 selected_visible=0
[ml] tracks ready item=1313439270 count=153 changed=1 cached=0 complete=1
```

最终列表选择为 `-1`，没有误选第 23 行的其它歌曲；服务器响应恢复 153 首后，
顶部歌曲仍保持在 `top_row=14`。

#### 回归

搜索功能回归：

```text
spiral -> 3 首
清空 -> 1774 首
```

日志无新增 `[fault]`。

### 截图与工具

```text
out/p4-3-before.png
out/p4-3-after.png
out/playlist-snapshot-before-p4-3.bin
out/playlist-snapshot-clean-p4-3.bin
```

`tools/necloud-search-probe.ps1` 已扩展：

- `-ClickRow N`：滚动到并点击指定行；
- 输出 `count / top / selected / status`；
- 仍可用于喜欢视图的搜索过滤和双击首行。

### 限制

- 只恢复单选状态；当前列表是单选列表，多选不在范围。
- 顶部位置按顶部歌曲 ID 恢复；如果该歌曲被删除，则退回旧行号并钳制到新长度。

---

## 歌单更新同步（M2 收尾）

> 问题：平台上的歌单发生变化时，Winamp 这边会怎么样？
> 结论：歌单列表自动增量同步，歌单内歌曲在每次打开时重新拉取。以下均为本机实测。

### 1. 三类更新分别怎么处理

| 云端变化 | 触发方式 | Winamp 行为 |
|---|---|---|
| 新增歌单 | 每 60 s 检查一次，TTL 到期（默认 300 s）后请求 `/api/playlists` | 在「我的歌单」末尾新增节点，不重建其它节点 |
| 删除歌单 | 同上 | 只删除对应节点 |
| 歌单改名 | 同上 | `ML_IPC_TREEITEM_SETINFOW` 原地改标题，节点句柄不变 |
| 歌单顺序变化 | 同上 | 检测到顺序不一致才重建「我的歌单」子树，并按稳定节点 ID 恢复选中 |
| 歌单内加歌/删歌/换序 | 双击或回车打开该歌单 | 每次都重新请求 `/pl.m3u`（服务端不缓存），整体重新注入原生播放列表 |
| 正在播放的列表 | — | 不自动改写，避免打断播放；下次打开该歌单时生效 |

### 2. 关键实现

#### 2.1 稳定节点 ID

旧实现用 `kPlaylistBase + index` 分配节点 ID，任何增删都会让后面所有歌单换 ID，
选中状态和点击分发全部错位。现在改为由歌单 ID 稳定派生：

```text
h = mix64(playlist_id)
node_id = kPlaylistBase + (h % kPlaylistSpan)   // 冲突时线性探测
```

因此增删其它歌单、云端重排都不会改变已有节点的 ID。

#### 2.2 增量 diff

`ApplyPlaylists` 不再「清空后重建」，而是：

1. 云端已不存在的歌单 → `ML_IPC_TREEITEM_DELETE`；
2. 标题变化 → `ML_IPC_TREEITEM_SETINFOW`（`mask=MLTI_TEXT`）；
3. 新歌单 → `ML_IPC_TREEITEM_ADDW`；
4. 只有顺序与云端不一致时才重建子树，重建后用 `ML_IPC_TREEITEM_GETHANDLE` +
   `ML_IPC_TREEITEM_SELECT` 恢复原选中项。

#### 2.3 刷新节奏

```ini
; %APPDATA%\Winamp\necloud.ini
[ml]
refresh_seconds=300
```

- 插件启动即加载一次歌单树，不再需要先点「我的歌单」。
- 定时器周期 = `min(refresh_seconds, 60)` 秒；真正发请求受 `refresh_seconds` TTL 限制。
- 双击/回车「我的歌单」强制刷新。
- 失败不弹窗，日志只在错误内容变化时记录一次，之后按 TTL 重试。

### 3. 实测记录（2026-10-29）

测试期间把 `refresh_seconds` 设为 5，便于观察；测完已恢复 300。
写操作通过 `src/necloud/tests/playlist_mutate.exe` 调用真实接口完成，临时歌单已删除。

#### 3.1 新增

```text
23:00:15.496 [ml] add id=1313159064 ... title=NECloudOrder-B
23:00:15.501 [ml] add id=1313209882 ... title=NECloudOrder-A
23:00:15.501 [ml] playlists ready count=59 added=2 renamed=0 reorder=0
```

只新增 2 个节点，其余 57 个节点未动。

#### 3.2 改名

```text
22:59:05.418 [ml] set title handle=099764C0 result=0 title=NECloudSyncTest-B
22:59:05.419 [ml] playlists ready count=58 added=0 renamed=1 reorder=0
```

树读取结果确认标题已变为 `NECloudSyncTest-B`，节点句柄未变。

#### 3.3 删除

```text
22:59:25.825 [ml] playlist removed id=18538752875 name=NECloudSyncTest-B
22:59:25.826 [ml] playlists ready count=57 added=0 renamed=0 reorder=0
```

树条目从 79 回到 78，临时节点消失。

#### 3.4 顺序变化

```text
23:00:35.812 [ml] playlist order changed, rebuilding subtree
23:00:36.031 [ml] playlists ready count=59 added=59 renamed=0 reorder=1
23:00:45.413 [ml] playlists ready count=59 added=0 renamed=0 reorder=0
```

重建后树中的顺序为 `NECloudOrder-A` → `NECloudOrder-B`，与云端一致；下一次刷新零变更。

#### 3.5 歌单内加歌

```text
ADD_OK playlist=18538671304 songs=1     # 加入 1901371647
#EXTINF:256,陈奕迅 - 孤勇者

ADD_OK playlist=18538671304 songs=1     # 再加入 27856088
#EXTINF:282,Son Lux - Lost It To Trying
#EXTINF:256,陈奕迅 - 孤勇者
```

`/pl.m3u` 立即反映新增歌曲，无缓存。随后在 Winamp 中激活该歌单：

```text
23:02:37.844 [ml] tree click id=1313349343 action=2
23:02:38.116 [ml] send 2 streams result=0
```

原生播放列表得到 2 条，开始播放。

### 4. 已知限制

| 项 | 状态 |
|---|---|
| 顺序变化时重建子树 | 会丢失「我的歌单」的展开状态；选中项会按 ID 恢复 |
| 时长列 | `itemRecordW.length` 已按毫秒传入（`秒 × 1000`）。`IPC_WRITEPLAYLIST` 导出中，已播放条目为正确秒数（282），未播放条目仍为 `-1`，说明 Winamp 对 URL 条目的时长可能只在解码后回填。**未通过界面确认**，标记为未验证 |
| 刷新间隔下限 | 5 秒，避免误配成 0 造成请求风暴 |

### 5. 复现

```bat
cmd /c "src\necloud\tests\build_playlist_mutate.bat"
cmd /c "src\necloud\tests\playlist_mutate.exe" list
cmd /c "src\necloud\tests\playlist_mutate.exe" create TestName
cmd /c "src\necloud\tests\playlist_mutate.exe" rename <id> NewName
cmd /c "src\necloud\tests\playlist_mutate.exe" delete <id>
```

日志：`%APPDATA%\Winamp\necloud.log`

---

## 私人 FM 与流式歌单落地方案（2026-10-30）

### 0. 实施状态（2026-10-30 收口）

本文档是设计稿；**最终实现与本文早期设计有三处关键差异**，以
`docs/fix-private-fm.md` 为准：

1. 首批 10 首、续接 6 首、尾部阈值 3 首（不是 20/10）；
2. **不再临时关闭 shuffle/repeat**。Winamp 在 ML 插件 `quit()` 之前保存设置，
   「关闭再恢复」会在重启后残留 `shuffle=0`。改为 subclass 主窗口拦截
   `IPC_GET_NEXT_PLITEM=636` 返回顺序下一项；
3. 「上一首」不再依赖 637 返回值（外部查询恒被 Winamp 覆盖为 -1），
   改为接管 `WM_COMMAND 40044`，在 FM 会话内做 `SETPLAYLISTPOS(pos-1)`。

另外 FM-2 的「媒体库镜像视图」已提前实现：右侧列表与原生播放列表逐项对应，
支持封面、双击定位、右键收藏与红心。

### 1. 结论

Winamp 的播放核心是「静态播放列表 + 顺序/随机指针」，没有真正的无限流对象。
要做得像原生功能，正确方向不是做一个播放器窗口，而是：

> 把流式歌单物化成 Winamp 原生播放列表，并在接近列表尾部时由后台静默续接。

推荐主方案：

1. 首次进入「私人 FM」时，一次取 10 首，写入原生播放列表；
2. 播放位置进入最后 3 首时，后台再取 6 首，用 `IPC_ENQUEUEFILEW` 追加；
3. 用户看到的始终是 Winamp 原生播放列表、原生封面、原生红心；
4. 插件只维护「FM 会话」状态，不接管播放、不自己解码、不画播放器。

这样既保留原生体验，也能做到用户感知上的「无限播放」。

### 2. 三种方案对比

| 方案 | 做法 | 优点 | 问题 | 结论 |
|---|---|---|---|---|
| A. 静态批量 | 一次 20–30 首，播完手动换一批 | 最稳、改动最小 | 不是真正连续 | FM-1 先用 |
| B. 预取 + 自动追加 | 尾部前 3 首触发下一批，追加到原列表 | 原生体验最好，用户无感 | 需要处理随机/重复/手动跳歌 | **主方案** |
| C. 独立 FM 视图/窗口 | 自绘列表、自己控制下一首 | 概念最像流媒体 | 破坏 Winamp 原生列表与皮肤 | 不做 |

### 3. 已验证的 Winamp 能力

依据 `src/sdk/wa_ipc.h`：

```text
IPC_GETLISTLENGTH = 124       // 当前播放列表长度
IPC_GETLISTPOS = 125          // 当前播放位置
IPC_GETOUTPUTTIME = 105       // mode 0=毫秒位置, mode 1=总秒数
IPC_GET_SHUFFLE = 250
IPC_SET_SHUFFLE = 252
IPC_GET_REPEAT = 251
IPC_SET_REPEAT = 253
IPC_ENQUEUEFILEW = 1100       // 追加文件/URL，不清空、不改变播放状态
IPC_GET_NEXT_PLITEM = 636     // 播放结束/下一首时向主窗口请求下一项
```

其中：

- `IPC_ENQUEUEFILEW` 是自动续接的核心，追加时不会打断当前播放；
- `IPC_GET_NEXT_PLITEM` 可用于精确 hook「下一首」决策，但需要 subclass
  Winamp 主窗口，和 JTFE 等插件存在兼容风险，放 FM-2 之后再评估；
- FM-1 用 500 ms 定时轮询 `pos/len` 即可，不需要 subclass。

### 4. 服务端设计

#### 4.1 音乐平台接口

已对照工作区内的参考实现
`re/refs/NeteaseCloudMusicApi-4.32.0.tgz`（模块源码，非猜测）：

```text
POST /weapi/v1/radio/get
body: {"csrf_token":""}
response: data[]  // 每项为歌曲

POST /weapi/radio/like
body: {alg:"itembased", trackId, like:true, time:"3", csrf_token}

POST /weapi/radio/trash/add
body: {songId, alg:"RT", time:25, csrf_token}
```

参考实现中的原始模块分别是：

```text
personal_fm.js   -> /api/v1/radio/get
like.js          -> /api/radio/like
fm_trash.js      -> /api/radio/trash/add
```

这些模块使用 `crypto='weapi'`，请求器会把 `/api/` 前缀替换成 `/weapi/`，
与上表一致。

落地前仍必须在 FM-0 用当前账号实测一次，确认：

1. `data` 数组的元素是否可直接交给 `FillSong`；
2. 每首歌是否带 `alg`，以及是否需要把该值回传给 `radio/like`；
3. `radio/trash/add` 的返回码与「跳过当前项」的客户端行为。

「喜欢」建议走 `radio/like` 而不是现有 `/weapi/song/like`：前者同时更新
FM 推荐反馈，后者只改红心；本地 `g_liked_ids` 仍由插件即时更新，界面无差别。

可选的 FM 模式接口：

```text
POST /weapi/v1/radio/get
body: {mode, subMode, limit:3, csrf_token}
```

模式值可参考 `personal_fm_mode.js` 的注释（`DEFAULT` / `FAMILIAR` /
`EXPLORE` / `SCENE_RCMD` 等），V1 不做模式切换。

#### 4.2 本地端点

建议新增（保持只监听 `127.0.0.1`）：

```text
GET /api/fm?count=10
→ {"ok":true,"tracks":[...],"session":"fm-1"}

GET /pl.m3u?fm=1&count=20
→ 初始 20 首的 M3U，复用现有 /s/<id>.mp3

GET /api/fm/feedback?id=<songId>&action=like|dislike&alg=<alg>&time=<sec>
→ {"ok":true}
```

服务端维护单用户 FM 会话：

```cpp
struct FmSession {
  std::mutex mutex;
  std::set<long long> seen;   // 上限 500，防止同一会话重复
  std::deque<long long> recent;
  std::string token;
};
```

去重只在本会话内做，不写入长期缓存；Winamp 重启后允许重新推荐。

#### 4.3 与现有接口的关系

- 播放仍然走 `/s/<songId>.mp3`，不新建音频协议；
- 封面仍然走 `/api/cover`；
- 收藏仍然走 `/api/like` 与 `g_liked_ids`；
- FM 只新增「取下一批」和「反馈」两个端点。

### 5. 插件侧设计

#### 5.1 会话状态

```cpp
struct FmSessionState {
  bool active = false;
  bool fetching = false;
  uint64_t generation = 0;      // 丢弃旧批次的异步结果
  int cached_pos = -1;          // 只供 636 钩子读取，避免重入
  int cached_len = 0;
  bool cached_fm = false;
  size_t appended = 0;
  int batches = 0;
};
```

只允许 UI 线程修改 `active`，worker 只做网络请求并 `PostUi` 回传结果。

#### 5.2 启动流程

```text
双击「私人 FM」
  -> 请求 /pl.m3u?fm=1&count=10&reset=1
  -> 用现有 RequestOpen 逻辑载入原生播放列表
  -> 从第 0 首开始播放
  -> subclass 主窗口，FM 会话内接管 636 / 上一首按钮
  -> 启动 FM 续接定时器
```

注意：载入 FM 会替换当前播放列表，必须与「打开歌单」保持同样的用户预期；
不做静默插入当前列表，否则会污染用户已有队列。

**不要修改 shuffle/repeat**：Winamp 在插件 `quit()` 之前保存设置，
临时修改会在重启后残留。顺序播放由 636 钩子保证，见 5.4。

#### 5.3 自动续接

500 ms 定时器：

```text
pos = IPC_GETLISTPOS
len = IPC_GETLISTLENGTH
if active && len > 0 && pos >= len - 3 && !fetching:
    fetching = true
    worker: GET /api/fm?count=10
    UI: 对每首新歌 SendMessage(IPC_ENQUEUEFILEW, ...)
    UI: 更新 appended_ids / last_len
```

为什么是「最后 3 首」：

- 正常歌曲 3–5 分钟，提前 3 首约有 10 分钟余量；
- 网络失败时有 2 次重试窗口；
- 用户手动跳到倒数第 2 首也不会立刻断流。

#### 5.4 随机/重复

不修改用户的 shuffle/repeat（用户设置原样保留）。顺序性由插件保证：

```text
FM active && cached_fm:
  IPC_GET_NEXT_PLITEM (636) -> cached_pos + 1
  WM_COMMAND 40044          -> SETPLAYLISTPOS(cached_pos-1) + play
```

636 钩子内只能读缓存，不能再次 `SendMessage(IPC_GETLISTPOS)`，否则重入卡死。
637 的返回值会被 Winamp 主窗口覆盖，外部查询恒为 -1，因此不要依赖它。

#### 5.5 用户手动操作

| 操作 | 处理 |
|---|---|
| 手动点后面的歌 | 继续监控 `pos`，接近尾部照常追加 |
| 手动清空列表 | `len==0` 或列表锚点消失 -> 结束 FM 会话，恢复 shuffle/repeat |
| 打开其他歌单 | 检测播放列表不再包含 FM 条目 -> 结束会话 |
| 连续切歌 | 追加批次有去重，最多多请求一次 |
| 暂停 | 不追加，恢复播放后继续 |
| 退出 Winamp | `quit()` 中停止线程，恢复设置 |

#### 5.6 原生 UI 融合

FM-1 不加独立视图，只在树中加「私人 FM」节点：

```text
在线搜索
我喜欢的音乐
每日推荐
私人 FM
最近播放
我的歌单
收藏的专辑
账号与设置
```

双击节点 = 开始 FM 并载入原生播放列表。这样没有第二套列表、没有第二套
播放按钮，皮肤、封面、红心、快捷键全部沿用 Winamp。

FM-2 的镜像视图已实现（2026-10-30）：

- 数据来自插件内 `g_fm_queue`，与原生播放列表逐项对应；
- 双击某行 = `IPC_SETPLAYLISTPOS` 到对应原生项；
- 右键「喜欢 / 不喜欢」映射到 `/api/fm/feedback`；
- 该视图只是镜像，不拥有播放状态，避免双状态机。
- 目前只实现「喜欢」；「不喜欢」仍未做。

### 6. 与「每日推荐」的复用

「每日推荐」是静态流：一次 34 首，不追加。
「私人 FM」是动态流：批次取、去重、追加。

两者可以抽象成同一层：

```cpp
class StreamSource {
 public:
  virtual bool Start(std::vector<SongInfo>* first_batch, std::string* error) = 0;
  virtual bool Next(int count, std::vector<SongInfo>* batch, std::string* error) = 0;
  virtual bool Feedback(long long id, FeedbackAction action, std::string* error) = 0;
};
```

但第一版不要过度抽象：先把 FM 的「批次 + 追加」跑通，再决定是否抽接口。
每日推荐已经证明 `/api/tracks` + 快照 + 原生视图这条链路是稳的，FM 不应改动它。

### 7. 分阶段落地

| 阶段 | 内容 | 验收 |
|---|---|---|
| FM-0 | 用现有 WeApi 封装实测 `/weapi/v1/radio/get`，确认响应字段与 `alg`；实测 `radio/trash/add` 返回码 | 日志打印首批 10 首 id/name，不写 UI |
| FM-1 | 静态批次：树节点「私人 FM」、`/api/fm`、`/pl.m3u?fm=1`、载入 20 首 | 双击节点播放，列表 20 首，封面正常 |
| FM-2 | 自动续接：500 ms 轮询 + `IPC_ENQUEUEFILEW` + 去重 + 失败重试 | 连续播放 40 分钟不断流；手动跳到尾部仍能续接 |
| FM-3 | 反馈：右键喜欢/不喜欢；喜欢复用 `/api/like` | 喜欢后红心即时出现；不喜欢后跳过并拉新歌 |
| FM-4 | 镜像视图 + 无缝预取（复用 P3 `/prefetch`） | 切歌间隙 < 100 ms；列表行与原生播放项同步 |

### 8. 风险与未验证点

| 风险 | 等级 | 处理 |
|---|---|---|
| `/weapi/v1/radio/get` 字段与参考实现不一致 | 中 | FM-0 先实测，不凭记忆写解析 |
| `radio/trash/add` 的副作用不明确 | 中 | 先只做「喜欢」；不喜欢在 FM-0 验证后再开 |
| 随机/重复模式 | 中 | 不修改用户设置，改用 636/上一首命令钩子 |
| 用户手动清空/替换列表 | 中 | 锚点检测，自动结束会话 |
| 网络慢导致断流 | 中 | 提前 3 首 + 重试 + 本地 `/s/` 直链缓存 |
| 与 JTFE 等 subclass 插件冲突 | 中 | FM 开始时重新安装 subclass 置顶；637 不依赖返回值 |
| 版权/会员曲目不可播 | 低 | 复用现有 `/s/` 错误处理，失败自动跳过 |

### 9. 验收清单

1. 双击「私人 FM」后 2 秒内开始播放；
2. 播放列表初始 10 首，封面、标题、时长正常；
3. 播到第 8 首（`len-3`）前追加下一批 6 首，列表长度 10 -> 16；
4. 追加不打断当前播放，不改变当前选中项；
5. 连续 40 分钟无重复、无断流；
6. 手动跳到最后一首，仍能续接；
7. 打开其他歌单后 FM 会话结束，shuffle/repeat 恢复；
8. 退出 Winamp 再启动，无残留线程、无 `[fault]`；
9. 未登录时提示明确，不写空列表；
10. 网络断开时保留当前队列，恢复后继续追加。

---

## 私人 FM 落地记录（2026-10-30）

### 1. 结论

私人 FM 已按「原生播放列表 + 媒体库镜像视图」实现：

- 双击「私人 FM」→ 首批 9 首写入 Winamp 原生播放列表并从第 1 首播放；
- 播放位置进入尾部 3 首内 → 后台取 6 首，用 `IPC_ENQUEUEFILEW` 追加；
- 媒体库右侧显示与原生播放列表逐项对应的镜像列表（封面/标题/歌手/时长）；
- 镜像行支持双击定位播放、右键收藏、标题后红心；
- 不修改用户的 shuffle/repeat。

### 2. 关键设计

#### 2.1 不做独立播放器

FM 不新建播放器窗口、不自绘播放状态。播放列表、封面、快捷键全部走 Winamp
原生能力，插件只负责「取歌 + 追加 + 镜像」。

#### 2.2 不修改 shuffle/repeat

Winamp 在 ML 插件 `quit()` 之前就保存设置，早期「临时关闭再恢复」会导致
重启后 `shuffle=0` 残留。最终方案：

- 用户设置保持原值；
- subclass Winamp 主窗口，仅在 FM 会话内拦截 `IPC_GET_NEXT_PLITEM=636`，
  返回 `cached_pos + 1`，保证曲末与「下一首」按列表顺序走；
- 钩子内只读缓存值，不再次 `SendMessage`，避免重入卡死。

`IPC_GET_PREVIOUS_PLITEM=637` 的外部查询返回值会被 Winamp 主窗口 IPC 处理
覆盖（实测即使 subclass 返回常量，调用方仍收到 -1）。因此「上一首」改为在
subclass 中直接接管 `WM_COMMAND`（`WINAMP_BUTTON1=40044`）：

```text
FM 会话内 && pos > 0
  -> PostMessage(IPC_SETPLAYLISTPOS, pos-1)
  -> PostMessage(WM_COMMAND, 40045)   // play
```

实测 pos 5 → 4，标题随之为第 5 行。

#### 2.3 批次参数

| 参数 | 值 |
|---|---|
| 首批 | 9 首（radio/get 每批约 3 首，9 = 3 次调用刚好装满） |
| 续接批次 | 6 首 |
| 触发阈值 | `len - pos <= 3` |
| 轮询 | 500 ms |
| 失败重试 | 5 s 后（`retry_after`） |

#### 2.4 服务端接口

```text
POST /weapi/v1/radio/get          // 取 FM 歌曲
GET  /api/fm?count=8&reset=1      // JSON 曲目
GET  /pl.m3u?fm=1&count=10&reset=1
```

`/pl.m3u` 每首歌曲前新增一行扩展元数据，标准播放器会忽略：

```text
#NECLOUD-META:<albumId>\t<album>\t<coverUrl>
#EXTINF:87,Aphex Twin - QKThr
http://127.0.0.1:8787/s/16332586.mp3?fm=1
```

插件解析该行后填充镜像视图的专辑与封面；封面仍走 `/api/cover` 代理，
不新增图片协议。

#### 2.5 镜像视图

- `g_fm_queue` 与原生播放列表一一对应（索引 = 播放列表位置）；
- 首批加载后 `SyncFmView(true)`，续接后 `SyncFmView(false)`；
- 续接保留已有缩略图，不整表重拉，避免每批闪烁；
- 双击镜像行：FM 会话 active 且位置有效时只做 `IPC_SETPLAYLISTPOS`，
  不重建列表；
- 会话已结束时双击镜像行退化为「按镜像列表重建静态播放列表」，
  不启动新的 FM 会话；
- 收藏走现有右键菜单 → `/api/like` → `g_liked_ids` 即时更新红心。

### 3. 实测结果

#### 3.1 服务端

```text
GET /api/fm?count=1&reset=1   -> 200, 449 ms, 1 首
GET /api/fm?count=8&reset=1   -> 200, 1799 ms, 8 首
GET /api/fm?count=6           -> 200, 6 首
连续请求无重复
```

M3U 扩展行实测：

```text
#NECLOUD-META:173452449	Kairoclerosis	http://p1.music.126.net/...jpg
#EXTINF:465,kuatari - Soils Unknown, Atnor (Eastern Wetlands)
```

#### 3.2 播放与续接

```text
[fm] session start gen=2
[ml] send 10 streams result=0
[fm] initial playlist loaded streams=10
[fm] tail pos=7 len=10 request=6 gen=2
[fm] appended=6 total=6 batches=1        // 10 -> 16
[fm] tail pos=13 len=16 request=6 gen=2
[fm] appended=6 total=12 batches=2       // 16 -> 22
```

22 首去重结果：`total_ids=22 unique=22 duplicates=0`。

曲末顺序：`IPC_JUMPTOTIME` 跳到结束前 2.5 s，6 s 后
`pos 0 -> 1`，标题为第 2 首。

顺序钩子：

```text
FM:      pos=4  next=5
非 FM:   daily playing=1 next=4294967295 (-1)
上一首:  pos=5 -> 4（[fm] prev command）
```

#### 3.3 设置保持

退出日志：

```text
[necloud] quit
[fm] session stop gen=1 appended=12 batches=2
[fm] winamp subclass removed
```

重启后：`shuffle=1 repeat=0`（与退出前一致）。

#### 3.4 镜像视图

```text
[ml] fill view item=1313013771 rows=10 total=10
[ml] fill view item=1313013771 rows=16 total=16   // 续接后自动 +6
[fm] play from view pos=8                         // 双击镜像行，不重建列表
[ml] like request item=1313013771 id=2083285485 liked=1
[server] like id=2083285485 liked=1 ok
[ml] like ok item=1313013771 id=2083285485 liked=1
```

界面证据：

- `out/fm-view-v1.png`：10 行、封面、状态栏「私人 FM · 共 10 首」
- `out/fm-view-liked.png`：`suky baby ♥`，状态栏「已收藏：suky baby」
- `out/fm-view-append.png`：16 行、续接行封面正常
- `out/private-fm-playlist-final.png`：原生播放列表标题为
  `歌手 - 歌名`，无 `songId.mp3?fm=1`

本次会话 `[fault] = 0`。

#### 3.5 续接歌曲时长单位修复（2026-11-01）

根因是两个 Winamp SDK 入口的单位不同：

- `itemRecordW.length`：毫秒；
- `enqueueFileWithMetaStructW.length`：秒。

私人 FM 续接路径原先把秒再次乘以 `1000`，导致原生播放列表出现
`7483:20`、`6000:00` 等放大后的时长。现已改为：

```cpp
// enqueueFileWithMetaStructW.length 的单位是秒
item.length = stream.duration > 0 ? stream.duration : -1;
```

部署后的回归实测：

```text
08:03:17 [fm] tail pos=7 len=10 request=6
08:03:18 [fm] next batch gen=1 count=6
08:03:18 [fm] append id=496870939 dur=0 ...
08:03:18 [fm] appended=6 total=6 batches=1
```

通过 `IPC_WRITEPLAYLIST` 导出的当前 `Winamp.m3u` 中，6 首新增歌曲均为
`#EXTINF:-1`，未再出现放大后的异常时长。`dur=0` 表示本次 FM 接口没有提供
时长，插件按未知时长传入 `-1`，避免伪造或放大数值。

视觉截图复核：未执行（Computer Use 原生管道当前不可用）；已完成日志和
`Winamp.m3u` 的实际回归核验。

#### 3.6 重入不再换歌单（2026-11-01）

此前每次双击「私人 FM」都会走 `StartFmSession()`，把原生播放列表换成
10 首新歌。实测日志出现连续两次 `[fm] start requested`（08:30:57 / 08:30:59）。

现在命中 `g_fm_state.active && cached_fm && !g_fm_start_pending &&
!g_fm_queue.empty()` 时只把视图对齐到现有 `g_fm_queue`，并记录：

```text
[fm] reenter without refresh queue=22 pos=7
```

只有会话已停止（切到别的歌单并播放、或外部队列替换）才重新取歌。
普通单击浏览其它节点不会停会话，只有双击/回车激活才装载别的歌单。

### 4. 已知边界

| 项 | 现状 |
|---|---|
| Winamp 重启后镜像视图 | 内存队列为空，显示 0 首；重新双击「私人 FM」后恢复 |
| 切到其他歌单 | FM 会话停止，镜像保留最后队列；双击行按静态列表播放 |
| `IPC_GET_PREVIOUS_PLITEM` 外部查询 | 恒为 -1（Winamp 覆盖），已用 WM_COMMAND 接管规避 |
| FM 视图内搜索 | 未提供（与歌单视图一致，仅「我喜欢的音乐」/在线搜索有搜索框） |
| FM 续接时长 | 已修复秒/毫秒单位错误；接口未给时长时显示未知值，播放或 Winamp 读取到音频信息后再由原生能力补全 |
| 40 分钟连续播放 | 未执行；已验证 2 次续接、22 首、曲末顺序切换 |
| 不喜欢 / 跳过反馈 | 未实现 |

### 5. 回归命令

```powershell
# 构建
& $env:ComSpec /c 'cd /d src\necloud && build.bat'
& $env:ComSpec /c 'cd /d src\ml_necloud && build.bat'

# 部署
Copy-Item 'src\necloud\gen_necloud.dll' `
  'Winamp\Plugins\gen_necloud.dll' -Force
Copy-Item 'src\ml_necloud\ml_necloud.dll' `
  'Winamp\Plugins\ml_necloud.dll' -Force

# 打开私人 FM
pwsh -NoProfile -ExecutionPolicy Bypass `
  -File 'tools\winamp-tree.ps1' `
  -Find '私人 FM' -MaxDepth 2 -DoubleClick
```

---

## 在线搜索 V1（2026-10-30）

### 结论

在线搜索已按原生媒体库形态落地：树节点「在线搜索」在「NECloud」下，
点击后复用媒体库右侧原生视图区域，不弹独立窗口，不引入 WebView。

V1 范围：

- 仅搜索歌曲，按 Enter 或点击原生「搜索」按钮发起；
- 每次显示前 100 条；
- 原生 `EDIT` 搜索框 + 原生 `SysListView32` + 原生 `STATIC` 状态栏；
- 封面、双击播放；
- 旧请求结果按 serial 丢弃；
- 搜索词和结果只进入进程内 LRU，不写磁盘；
- 无结果返回空列表，不弹 MessageBox。

V2 预留点：

- 服务端已支持 `offset` / `limit`，响应已带 `total` / `hasMore`；
- UI 的搜索 serial、查询词、总数、更多标记已独立于普通歌单视图；
- 搜索缓存键已包含 `query + offset + limit`；
- V2 可在不改播放链路的前提下增加歌曲/专辑/歌单页签、分页、历史、筛选与高亮。

### 实现

#### 服务端

新增：

```text
GET /api/search?q=<urlencoded>&limit=100&offset=0
```

响应：

```json
{
  "ok": true,
  "query": "spiral",
  "total": 329,
  "offset": 0,
  "limit": 100,
  "hasMore": true,
  "tracks": []
}
```

`tracks` 字段与 `/api/tracks` 完全一致，复用媒体库解析和播放逻辑。

客户端调用：

```text
POST /weapi/cloudsearch/get/web
{
  "s": query,
  "type": 1,
  "limit": 1..100,
  "offset": 0..10000,
  "total": true,
  "csrf_token": ""
}
```

无结果时音乐平台仍返回 `result`，但省略 `songs`；V1 将其识别为
`200 + total=0 + tracks=[]`，不再误报 502。

#### 媒体库

- 节点 ID：`0x4E430009`，标题「在线搜索」；
- 视图仍是 `NECloud.MLView`，与歌单视图共用行映射、封面和播放链路；
- 在线视图不套用「我喜欢的音乐」本地过滤；
- 搜索框右侧是原生 `BUTTON`（控件 ID 4，宽 58 px），输入框自动让出宽度；
- 搜索框子类化在 `WM_GETDLGCODE` 返回 `DLGC_WANTALLKEYS`，
  避免视图所在的 `#32770` 对话框把 Enter 当默认按钮处理；
- `WM_KEYDOWN VK_RETURN` 与按钮 `BN_CLICKED` 调用同一个 `StartOnlineSearch`，
  输入过程不发请求；不再对父对话框调用 `DM_SETDEFID`（会把对话框默认
  按钮 ID 改成视图内控件 ID，实测会清空输入框）；
- 状态文案：`输入关键词后按回车`、`正在搜索…`、`找到 N 首 / 共 M 首`、
  `无结果`、`搜索失败：原因`；
- 登录变更时递增 serial、清空旧结果，提示 `登录已变更，请重新搜索`。

#### 缓存

- 进程内；TTL 300 秒；最多 64 条；键含 query/offset/limit；
- 仅缓存成功结果，包括空结果；
- 不写 `%APPDATA%\Winamp\necloud_cache`；
- 登录变更时由工作线程下一次任务前清空。

### 实测

环境：Winamp 5.666 / 经典 2.x 皮肤 / 当前登录账号。

| 项目 | 结果 |
|---|---|
| `/api/search?q=spiral&limit=100&offset=0` | 200，`total=329`，`tracks=100` |
| 中文 `石` | 200，`total=330`，首条 `石 / 鈴木常吉` |
| 空 `q` | 400 |
| `limit=999` | 响应 `limit=100`，`tracks=100` |
| 在线搜索视图 | 100 行，`找到 100 首 / 共 329 首` |
| 点击「搜索」按钮 `spiral` | 100 行，`找到 100 首 / 共 329 首`，输入框保留 `spiral` |
| 搜索框 `WM_KEYDOWN VK_RETURN` `月` | 100 行，`找到 100 首 / 共 331 首`，输入框保留 `月` |
| 搜索框 `WM_GETDLGCODE` | 返回 `4`（`DLGC_WANTALLKEYS`） |
| 双击第一行 | Winamp 标题 `1. LONGMAN - spiral - Winamp` |
| 滚动到第 49–62 行 | 封面与对应歌曲一致，状态栏仍正常 |
| 无结果长中文查询 | 0 行，`无结果`，无弹窗 |
| 连续 `天空` → `夜` | 日志只有 serial=3 生效，serial=2 被丢弃 |
| 重复 `夜` | 日志 `search cache hit`，第二次约 2 ms 应用结果 |
| 空回车 | 0 行，`输入关键词后按回车` |
| 600 字节查询 | 不请求，状态 `关键词过长（最多 512 字节）` |
| 重启 Winamp | 节点、视图、搜索框、状态栏正常重建 |
| 日志 | 本轮无新增 `[fault]` |
| 真实键盘 Enter | 未验证：本机前台聚焦被系统拒绝，无法可靠注入硬件按键 |

截图：

```text
out/online-search-v1-window.png
out/online-search-scroll.png
out/online-search-button-final.png
```

### 涉及文件

```text
src/necloud/netease.h/.cpp
src/necloud/server.h/.cpp
src/ml_necloud/ml_necloud.cpp
tools/necloud-search-probe.ps1
tools/winamp-tree.ps1
```

### V1 明确不做

- 专辑 / 歌单搜索页签；
- 无限滚动与自动翻页；
- 搜索历史与联想；
- 条件筛选与关键词高亮；
- 独立搜索弹窗或 WebView。

---

## 在线搜索 V2 设计（2026-10-30）

### 目标

在 V1（歌曲搜索）之上扩展为完整的媒体库搜索页，仍复用右侧原生视图，
不弹独立窗口、不引入 WebView、不改动 V1 的播放链路。

V2 范围：

1. 单曲 / 专辑 / 歌单 三种结果类型；
2. 分页加载，滚动到底自动续页；
3. 列排序与关键词高亮。

> 2026-10-30 决定：搜索历史持久化与下拉联想不做，V2-3 取消。

### 现有基础

| 位置 | 现状 | V2 复用方式 |
|---|---|---|
| `src/necloud/netease.cpp` `SearchSongs` | 只调 `type=1`，解析 `result.songs` | 增加 `SearchEntities(type)`，`type=1/10/1000` |
| `src/necloud/server.cpp` `ServeSearch` | `/api/search?q=&limit=&offset=` | 增加 `type` 参数，响应保持 V1 字段 |
| `src/ml_necloud/ml_necloud.cpp` `ViewState` | `tracks` + `visible_indices` 虚拟列表 | 歌曲继续用 `tracks`；专辑/歌单放独立 `entities` |
| `AlbumInfo` / `PlaylistInfo` | `/api/albums`、`/api/playlists` 已在用 | 搜索结果直接复用这两个结构 |
| `/api/tracks?album=` / `?playlist=` | 已支持 | 双击专辑/歌单后加载详情 |
| `config` | `necloud.ini` 原子写入 | 新增 `[search]` 段存历史 |

### 数据契约

```text
GET /api/search?q=<urlencoded>&type=song|album|playlist&limit=30&offset=0
```

- `type` 缺省为 `song`，保证 V1 客户端不受影响；
- `limit` 钳制 1..100，`offset` 钳制 0..10000；
- 音乐平台 `cloudsearch` 类型码：`1` 单曲、`10` 专辑、`1000` 歌单。

响应（按类型只带一个数组，`total/hasMore` 通用）：

```json
{
  "ok": true,
  "query": "spiral",
  "type": "album",
  "total": 24,
  "offset": 0,
  "limit": 30,
  "hasMore": false,
  "albums": [
    { "id": 123, "name": "Spiral", "artist": "LONGMAN",
      "cover": "http://...", "size": 12 }
  ]
}
```

- `type=song` 仍返回 `tracks`，字段与 V1 完全一致；
- `type=album` 返回 `albums`，复用 `AlbumInfo`；
- `type=playlist` 返回 `playlists`，复用 `PlaylistInfo` + `creator`；
- 空结果仍是 `200 + total=0 + 空数组`，不报 502。

### UI 结构

搜索栏一行，从左到右：

```text
[单曲] [专辑] [歌单]  [搜索框..................] [搜索]
```

- 三个类型按钮用 `BS_AUTORADIOBUTTON`，同一 `WS_GROUP`，高度 24；
- 切换类型不清空输入框，查询词非空时立即按新类型重搜（offset 归零）；
- 搜索框逻辑不变：`WM_GETDLGCODE = DLGC_WANTALLKEYS`，Enter 与按钮同一入口；
- 状态栏文案按类型变化：`找到 100 张专辑 / 共 24 张`、`找到 30 个歌单 / 共 812 个`。

列表列定义：

| 类型 | 列 |
|---|---|
| 单曲 | 封面 / # / 标题 / 歌手 / 时长（V1 原样） |
| 专辑 | 封面 / 专辑 / 歌手 / 曲目数 |
| 歌单 | 封面 / 歌单 / 创建者 / 歌曲数 |

列宽沿用现有 `LayoutColumns` 的比例算法，封面列固定 42 px。

### 数据模型

不把专辑/歌单硬塞进 `TrackEntry`，避免污染播放映射：

```cpp
enum class SearchKind { Song, Album, Playlist };

struct SearchEntity {
  SearchKind kind;
  long long id;
  std::wstring title;   // 标题 / 专辑名 / 歌单名
  std::wstring sub;     // 歌手 / 创建者
  std::wstring meta;    // 时长 / 曲目数 / 歌曲数
  std::wstring cover_url;
};
```

- `ViewState` 新增 `SearchKind search_kind`、`std::vector<SearchEntity> entities`；
- `search_kind == Song` 时继续走 `tracks` + `visible_indices`，播放链路零改动；
- 专辑/歌单时 `visible_indices` 指向 `entities`，`LVN_GETDISPINFO` 分支取字段；
- 行号列（`#`）只在单曲模式显示，其余类型隐藏该列。

### 交互

#### 双击

| 类型 | 行为 |
|---|---|
| 单曲 | `PlayTrackAt`（不变） |
| 专辑 | `GET /api/tracks?album=<id>`，在当前视图显示曲目 |
| 歌单 | `GET /api/tracks?playlist=<id>`，在当前视图显示曲目 |

进入详情后：

- 搜索栏下方保留一行 `← 返回搜索结果` 原生按钮（仅详情态显示）；
- 返回时恢复 `query / kind / 结果集 / 滚动位置`，不重新请求；
- 详情态复用 `tracks` 模型，播放、封面、双击行为与普通歌单一致；
- 详情头部状态栏显示 `专辑：<名称> · N 首`。

#### 分页

- 每页固定 100 条（`kOnlineSearchPageSize`），三类共用；
- `MaybeLoadMore` 在列表滚动/重绘后判断：
  `top + countPerPage + 8 >= rowCount` 时请求下一页（提前 8 行预取）；
- 请求格式 `search|item|serial|kind|offset|encodedQuery`，正常页不重叠；
- 状态栏统一显示 `已加载 N / 共 T`；加载中追加 `（加载中…）`；
  失败显示错误并 5 秒后自动重试；
- 新查询、切换类型、登录变更都会递增 `serial`，旧页/旧 serial/详情态
  响应直接丢弃；打开详情时也递增 `serial`，防止续页回填到详情曲目；
- 去重按 id：`MergeTracks` / `MergeEntities` 只追加未出现过的 id，
  空 id 不追加；
- 追加页保留顶部行、选中行与焦点行，只请求新增行的封面；
- 服务端 offset 上限 10000，到达后停止续页并收敛为 `has_more=false`。

##### 尾部修复（音乐平台深 offset 异常）

实测 `cloudsearch` 深分页并不稳定：

- 单曲 `offset=300&limit=100` 会回卷重复数据并返回 `hasMore=false`；
- 单曲 `offset=299&limit=100` 返回约 30 条，可补齐尾部；
- 专辑 `offset=300` 直接返回完整 503 条。

因此不能简单做“重叠 1 条分页”（实测会漏 1 条）。最终策略：

```text
正常分页不重叠
→ 若 hasMore=false 且 loaded < total
→ 请求 offset = total - 100 的尾部整页
→ 按 id 去重补齐
```

尾部修复只尝试一次（`search_tail_repair_done`），避免重复请求。

#### 排序与高亮

- 点击列头对该类型做本地排序：标题/歌手/曲目数/时长；
- 排序只重排 `visible_indices`，不改后端数组，避免播放索引错位；
- 再次点击同列切换升降序，列头画 ▲/▼（`HDN_ITEMCLICK` + `HDI_FORMAT`）；
- 高亮用 `NM_CUSTOMDRAW` 的 `CDDS_ITEMPREPAINT | CDDS_SUBITEM`：
  仅对标题/歌手列自绘，命中片段用高亮色，其余文本用系统色；
- 经典皮肤下取 `COLOR_WINDOWTEXT` / `COLOR_HIGHLIGHT`，不写死颜色；
- 高亮失败时回退默认绘制，不影响列表可用性。

### 封面

现有 `/api/cover?id=<songId>&url=` 以歌曲 id 为缓存键，专辑/歌单不能直接复用。

方案：扩展为

```text
GET /api/cover?key=s<id>|a<id>|p<id>&url=<coverUrl>
```

- `key` 前缀区分歌曲/专辑/歌单，避免 id 空间冲突；
- 旧参数 `id + url` 保留，V1 调用不变；
- 缓存文件名用 `key` 的哈希，现有封面缓存目录与清理逻辑不变。

### 阶段划分

| 阶段 | 内容 | 验收 |
|---|---|---|
| V2-1 | `type` 参数、专辑/歌单结果、类型按钮、详情/返回 | 三类各搜一次；双击专辑进详情再返回，结果与滚动位置不变 |
| V2-2 | 分页与自动续页、去重、serial 丢弃 | 已完成：单曲 329/329、专辑 503/503、歌单 323/323；serial 只保留最新；见下方实测 |
| V2-3 | ~~历史持久化、下拉联想、键盘操作~~ | 已取消（用户决定不做），不占用工时 |
| V2-4 | 列排序、关键词高亮 | 排序后双击播放正确曲目；高亮只作用于标题/歌手列 |
| V2-5 | 回归与文档 | V1 用例全过；无 `[fault]`；补 `docs/online-search-v2.md` 实测表 |

### V2-1 实测（2026-10-30）

环境：Winamp 5.666 / 经典 2.x 皮肤 / 当前登录账号。

| 项目 | 结果 |
|---|---|
| `/api/search?q=spiral&type=song&limit=5` | 200，`total=329`，5 首 |
| `/api/search?q=spiral&type=album&limit=5` | 200，`total=503`，5 张，首张 `SPIRAL / Frost Children / 14 首` |
| `/api/search?q=spiral&type=playlist&limit=5` | 200，`total=186`，5 个，创建者/歌曲数正常 |
| 专辑页签 `spiral` | 100 行，`找到 100 张专辑 / 共 503 张`，封面正常 |
| 歌单页签 `夜` | 100 行，`找到 100 个歌单 / 共 324 个` |
| 专辑详情（Enter/双击） | `专辑：SPIRAL · 14 首`，曲目、封面、状态栏正常 |
| 歌单详情 | `歌单：深夜释怀｜温柔旋律缝合心碎 · 89 首` |
| 返回搜索 | 恢复 100 行、查询词和状态栏，不重新请求 |
| 重复专辑查询 | 日志 `search cache hit kind=album`，约 1 ms 重填 |
| 单曲页签回归 | `找到 100 首 / 共 329 首`，六列与播放链路不变 |
| 日志 | 无新增 `[fault]` |

截图：

```text
out/online-search-v2-albums.png
out/online-search-v2-songs.png
```

未验证：真实鼠标双击（本机前台焦点受限，`SetForegroundWindow` 失败）。
列表 Enter 打开详情已实测；双击走同一个 `OpenEntityDetail` 入口。

#### 封面不刷新修复（2026-10-30）

现象：搜索或打开歌单后封面空白，点一下列表才恢复。

原因与修复：

- 专辑/歌单列表用合成键请求封面，但 `row_by_id` 存的是实体 id，
  `CoverReady` 回查不到行号，只加图不重绘；
  现改为 `row_by_id` 统一按封面缓存键建表，并保留逐行兜底扫描；
- `CoverReady` 原来只 `ListView_RedrawItems`，窗口非激活/被遮挡时
  `WM_PAINT` 会延迟到激活才处理；现追加 `UpdateWindow` 强制立即绘制；
- 缩略图缓存命中路径同样补一次行重绘。

副屏实机复验（2026-10-30 19:45–19:47，DISPLAY1，`CopyFromScreen`
原始屏幕截图，未使用 `PrintWindow`）：

| 场景 | 列表 | 选中项 | 结果 |
|---|---:|---:|---|
| 单曲 `spiral` | 100 / 329 | -1 | 封面自动显示，未点击行 |
| 专辑 `spiral` | 100 / 503 | -1 | 封面自动显示，未点击行 |
| 歌单 `夜` | 100 / 324 | -1 | 封面自动显示，未点击行 |
| 「我喜欢的音乐」 | 1774 | -1 | 可见行封面自动显示 |
| 自建歌单「迷核歌单」 | 21 | -1 | 可见行封面自动显示 |

日志无 `cover row missing`、无新增 `[fault]`。截图：

```text
out/verify-song-covers-secondary.png
out/verify-album-covers-secondary.png
out/verify-playlist-covers-secondary.png
out/verify-liked-playlist-secondary.png
out/verify-custom-playlist-secondary.png
```

### V2-2 实测（2026-10-30）

环境：Winamp 5.666 / 经典 2.x 皮肤 / 媒体库在 DISPLAY1 副屏
（`-2392,48,-1874,458`，518×410）。截图用 `CopyFromScreen` 原始屏幕采集。

| 场景 | 分页过程 | 最终 | 状态栏 |
|---|---|---|---|
| 单曲 `spiral` | 100 → 200 → 300 → 329 | 329 / 329 | `已加载 329 首 / 共 329 首` |
| 专辑 `spiral` | 100 → 200 → 300 → 503 | 503 / 503 | `已加载 503 张 / 共 503 张` |
| 歌单 `夜` | 100 → 200 → 300 → 323 | 323 / 323 | `已加载 323 个 / 共 323 个` |

尾部修复日志（单曲 `spiral`）：

```text
21:06:01.852 search page offset=300 received=100 added=0 count=300 total=329 more=0 repair=0
21:06:01.852 search more request offset=229 next=400 loaded=300 total=329 repair=1
21:06:02.600 search response offset=229 count=100 total=329
21:06:02.602 search page offset=229 received=100 added=29 count=329 total=329 more=0 repair=1
```

快速连续搜索 `夜 / spiral / 月`，只保留最新 serial：

```text
21:07:05.590 online search serial=9 kind=song q=夜
21:07:05.882 online search serial=10 kind=song q=spiral
21:07:06.210 online search serial=11 kind=song q=月
21:07:07.100 search response serial=9 q=夜 ...（丢弃）
21:07:07.691 search response serial=11 q=月 ...
21:07:07.693 search ready serial=11 count=100 total=331
```

选中行保持（`LVM_SETITEMSTATE` 选中第 20 行后滚动续页）：

| 页数 | 选中行 | 行文本 |
|---:|---:|---|
| 100 | 20 | `spiral` |
| 200 | 20 | `spiral` |
| 300 | 20 | `spiral` |
| 329 | 20 | `spiral` |

接口独立核对（单曲 `spiral`）：

```text
0/100 + 100/100 + 200/100 + 299/100 合并去重 → 329 条
0/100 + 100/100 + 200/100 + 229/100 合并去重 → 329 条
```

截图：

```text
out/pagination-secondary-current.png
out/pagination-secondary-current-preview.png
```

测试工具说明：探针最初把本进程的 `LVITEM*` 直接传给 32 位 Winamp 的
`LVM_SETITEMSTATE`，触发 `COMCTL32` 中的 `0xc000041d` 崩溃。已改为在目标
进程 `VirtualAllocEx` 分配 32 位 `LVITEM` 后再发消息；修复后同场景加速
续页、选中、截图均无崩溃。该崩溃属于探针缺陷，不是插件回归。

未验证：

- 网络失败后的 5 秒自动重试只做了代码路径与状态栏检查，未做断网实测；
- 单元级去重断言（重复 id / 空 id）尚未单独建测试，当前由接口合并
  计数与列表行数间接验证。

### 风险与约束

- 混合类型列表容易把行号映射写错：专辑/歌单模式禁止调用 `PlayTrackAt`；
- 自动续页必须带 serial，否则快速输入会把旧页拼到新结果后面；
- 详情态返回依赖内存快照，重启后不恢复详情，只回到空搜索页；
- 高亮自绘要处理 `CDRF_NOTIFYSUBITEMDRAW` 返回值，否则会整行变色；
- 中文输入法下 Enter 先上屏，搜索仍以按钮/第二次 Enter 为准（V1 已知）；
- 分页、排序、高亮全部在 UI 线程，单页数据量必须钳制，避免卡顿。

### 明确不做

- 云搜索的专辑/歌单分页超过 10000 条；
- 搜索词拼音联想与远程热词；
- 多条件筛选（音质、年份、时长区间）；
- 搜索结果导出或加入本地播放列表文件。
- 搜索历史持久化与输入联想（V2-3 取消，2026-10-30）。

---

## 歌单细分 + 媒体库「正在播放」替换（2026-11-01）

### 1. 结论

- 「我的歌单」拆成「我创建的歌单」与「我收藏的歌单」两个一级节点。
- 媒体库自带的「正在播放」节点被删除，替换为本插件的「正在播放」，
  右侧显示 Winamp 原生播放列表（当前队列）的实时镜像。

实测：

```text
[ml] playlists ready count=57 created=7 subscribed=50 added=57 ...
[ml] now playing replaced id=8015 builtin=8001
[ml] tree click id=8015 action=3
[ml] now playing fill rows=16 pos=4
[ml] oncreateview id=8015 existed=0 ms=11.8
```

### 2. 歌单细分

#### 2.1 数据来源

音乐平台 `/weapi/user/playlist` 每项带 `subscribed` 布尔字段：

- `false` → 我创建的歌单；
- `true` → 我收藏的歌单。

老响应缺少该字段时退化为比较 `creator.userId` 与当前账号 `userId`。

改动：

| 文件 | 内容 |
|---|---|
| `src/necloud/netease.h` | `PlaylistInfo` 增加 `bool subscribed` |
| `src/necloud/netease.cpp` | 解析 `subscribed`，缺失时按 creator 回退 |
| `src/necloud/server.cpp` | `/api/playlists` 输出 `subscribed` |
| `src/ml_necloud/ml_necloud.cpp` | 两组节点、`PlaylistEntry/PlaylistNode.subscribed`、分组重建 |

#### 2.2 树与状态

- `kCreatedPlaylistsId=0x4E430004`（我创建的歌单）
- `kSubscribedPlaylistsId=0x4E43000C`（我收藏的歌单）
- 空组占位：`（暂无歌单）` / `（暂无收藏歌单）`
- 收藏状态变化（创建 ↔ 收藏）时节点换父节点重建，避免残留错组。
- 组内顺序沿用云端顺序；仅顺序变化才重建子树。

### 3. 「正在播放」替换

#### 3.1 为什么不用 OnCreateView 接管

实测 gen_ml 只对插件自建节点派发 `ML_MSG_TREE_ONCREATEVIEW`；
点击系统「正在播放」（ML item id=8001）时只有 `ML_MSG_TREE_ONCLICK`，
没有 `ONCREATEVIEW`，因此无法用返回 HWND 的方式替换系统视图。

#### 3.2 实际做法

1. 每 2 秒（复用 `kNowPlayingTimerId`）调用 `EnsureNowPlayingNode()`。
2. 用 `ML_IPC_TREEITEM_GETROOT/GETNEXT/GETINFOW` 找到标题为
   `正在播放` / `Now Playing` 的系统节点。
3. `ML_IPC_TREEITEM_INSERTW` 插入我们的同名节点，`GETINFOW` 读回
   gen_ml 分配的 ID（实测 8015），再 `ML_IPC_TREEITEM_DELETE` 删除系统节点。
4. 后续点击/建视图用这个动态 ID 派发，不写死。
5. 系统节点若被 gen_ml 重建，定时器会再次清理同名非本节点。

#### 3.3 视图数据

- `IPC_GETLISTLENGTH` / `IPC_GETLISTPOS` 取队列长度与当前项。
- `IPC_PE_GETINDEXTITLEW`（进程内）取每行标题与 `filelength` 字符串，
  解析 `m:ss` / `h:mm:ss` 为秒。
- `IPC_GETPLAYLISTFILEW` 取文件名，命中 `/s/<id>` 时复用封面缓存。
- 标题按 `" - "` 拆成歌手 + 歌名（与 `ParseM3uStreams` 一致），填满右侧「歌手」列。
- 封面：原 `RequestCoversRange` 遇到空 `cover_url` 会直接跳过，导致
  「正在播放」无封面；已去掉该限制，改由服务端 `/api/cover?id=&url=`
  用 `SongDetail` 按歌 id 补齐（实测 200 / image/jpeg / 26042 B）。
- 长度不变时不重建列表，只在换曲时移动选中行并刷新状态栏
  `正在播放 · 第 N 首 / 共 M 首`。
- 双击行 = `IPC_SETPLAYLISTPOS` + 播放命令，直接定位原生队列。

#### 3.4 已知边界

| 项 | 现状 |
|---|---|
| 节点位置 | 系统节点删除后，我们的节点由 `INSERTW` 追加到一级列表末尾。实测该 Winamp 5.666 的 `INSERTW` 不按 "insert after" 生效（尝试 id / handle 两种写法均追加），因此无法回到顶部 |
| 语言 | 仅识别「正在播放」/「Now Playing」标题 |
| 超大队列 | 每次点击全量读取当前播放列表；长度不变时定时器不重建 |

#### 3.5 可选调整

若希望节点出现在我们自己的分组里（而不是一级列表末尾），
可把 `AddItem(0, ...)` 改为 `AddItem(kRootId, kNowPlayingId, ...)`，
让「正在播放」成为「NECloud」的第一个子节点。

#### 3.6 已关闭替换（2026-11-01）

`kReplaceBuiltinNowPlaying = false`，不再删除系统节点、也不再插入自己的节点，
Winamp 自带的「正在播放」（ML item id=8001）恢复原位。
`RefreshNowPlayingView` 等代码保留，改回 `true` 即可重新启用。

#### 3.7 原生「正在播放」节点显示当前队列（2026-11-12）

保留 gen_ml 原生「正在播放」树节点及其第一行位置。点击该节点后，
等待 gen_ml 创建右侧系统视图，再在同一父窗口、同一视图矩形上显示插件的
Winamp 原生队列镜像；点击其他节点时隐藏镜像。这样不改动系统树结构，
也避开了本 build 的 `INSERTW` 插入顺序限制。

- 队列数据仍从 Winamp 原生播放列表读取，行内交互复用现有正在播放视图。
- 序号列给当前播放行显示 `▶`，独立于选中状态：用户点别的行后仍能看出哪首在播。
- 底部状态栏显示 `正在播放：歌手 - 歌名 · 第 N 首 / 共 M 首`。
- 右上角「定位」按队列位置选中并把当前行滚到中间；不依赖音乐平台 id，
  本地曲目也能定位。实测 35 首队列、第 12 首：滚到顶部后点定位，
  `LVM_GETTOPINDEX` 0 → 6，选中行保持 11。
- 父视图尺寸变化时按当前系统视图矩形同步覆盖层位置和尺寸。
- 退出时先移除父窗口 subclass，再由视图生命周期统一销毁覆盖层。
- 已实测：点击第一行后右侧显示队列镜像，左侧树保持可见；切到「本地媒体」
  后镜像隐藏且本地媒体表头恢复。
- 待补实测：再次点击第一行的复用行为、播放切换后的选中行联动，以及完整退出/
  重启后的资源清理。播放器在本次续做时已关闭，后续验证需在副屏恢复运行后完成。

### 4. 回归命令

```powershell
cmd /c "cd /d src\necloud && build.bat"
cmd /c "cd /d src\ml_necloud && build.bat"

Copy-Item 'src\necloud\gen_necloud.dll' 'Winamp\Plugins\gen_necloud.dll' -Force
Copy-Item 'src\ml_necloud\ml_necloud.dll' 'Winamp\Plugins\ml_necloud.dll' -Force
```

验证：

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File tools\winamp-tree.ps1 -Ids -MaxDepth 1 -MaxItems 20
pwsh -NoProfile -ExecutionPolicy Bypass -File tools\winamp-tree.ps1 -Find '正在播放' -Activate
Get-Content "$env:APPDATA\Winamp\necloud.log" | Select-String 'now playing'
```

### 5. 播放列表偶发显示 URL（2026-11-01）

现象：Winamp 播放列表编辑器里个别条目显示成
`http://127.0.0.1:8787/s/<id>.mp3?fm=1`。

排查：

- 服务端 M3U 正常：`/pl.m3u?liked=1` 1775 条 `#EXTINF`，空标题 0、URL 标题 0。
- 结症在客户端：只要传给 Winamp 的标题为空，Winamp 就退回显示文件名/URL。

已加四处兜底，保证永远不把 URL 当标题：

| 位置 | 兜底 |
|---|---|
| `/api/tracks` 解析 | `track.name` 为空 → `歌曲 <id>` |
| `PlayTrackAt` 构造 `itemRecordW` | `track.name` 为空 → `歌曲 <id>` |
| `AppendFmStreams` | `display` 为空 → `歌曲 <id>` / `未知曲目` |
| `ParseM3uStreams` | 缺 `#EXTINF` → `未知曲目`（不再用 URL） |

### 6. 播放列表时长显示成毫秒（2026-11-01）

现象：播放列表编辑器里出现 `#EXTINF:266000`、`142000` 这类值，即把毫秒当秒显示。

根因：`itemRecordW.length` 的单位是**秒**（与 `enqueueFileWithMetaStructW.length`、
`mlPlaylist.length` 一致），但两处仍在乘 1000：

| 位置 | 修正 |
|---|---|
| `PlayTrackAt` 构造 `itemRecordW` | `track.duration * 1000` → `track.duration` |
| FM 首批 `itemRecordW` | `stream.duration * 1000` → `stream.duration` |

实测证据：导出 `Winamp.m3u` 时 300 条里有大量 `266000`、`267000`、`142000`。
已存在的旧条目要等 Winamp 读取过音频后才会被修正，新建条目立即正确。

---

## 设置页音质档位与会员分组（2026-11-01）

### 1. 结论

- 音质下拉框按官方分组标注：`极高 320k（VIP）`、`无损 FLAC（VIP）`、
  `Hi-Res 无损（SVIP）`。
- 设置页顶部显示当前会员与到期时间。
- 不可用的档位置灰且无法选中。

### 2. 档位判定依据（实测）

#### 2.1 会员信息

`/weapi/music-vip-membership/front/vip/info`：

| 字段 | 本账号 |
|---|---|
| `associator` | vipCode 100，level 7，到期 2026-11-10 |
| `musicPackage` | vipCode 220，level 7，同一到期 |
| `familyVip` | expireTime 0（无） |
| `redplus` | 到期 2025-07-18（已过期） |
| `redVipLevel` | 7 |

`account.vipType = 11`、`profile.vipType = 110`。

#### 2.2 为什么不用 vipType 判档

对 3 首歌请求 `hires`，全部返回 `level = lossless`，且 `size` 与 lossless
字节级一致；同时 `song/enhance/privilege` 给出 `maxbr = 999000`（歌曲本身
有 Hi-Res 母带）。说明是账号权限不足，而非歌曲限制。

因此 `vipType=110` 并不等于 SVIP，不能用来判档。

判定规则改为：**请求 hires 后服务端实际返回 `level == "hires"` 才算可用**。

### 3. 实现

| 位置 | 改动 |
|---|---|
| `src/common/url_cache.h` | `Entry` 增加 `level`，缓存命中也能知道实际档位 |
| `src/necloud/netease.cpp` | 解析 `player/url/v1` 的 `level`，命中/写入缓存 |
| `src/necloud/server.cpp` | 新增 `/api/quality/capabilities`，结果缓存 10 分钟 |
| `src/ml_necloud/settings_dialog.cpp` | 标签加会员后缀、owner-draw 灰化、拦截选择 |

`/api/quality/capabilities?ids=<id,id,id>` 流程：

1. 读 `vip/info` 得到 `vip` / `musicPackage` / 到期日；
2. 对候选歌查 `song/enhance/privilege`，取第一首 `maxbr >= 900000` 的；
3. 对这首请求 `hires`，`level == "hires"` 才把 `hires` 置为可用；
4. 有样本才写缓存，避免无参调用覆盖已探测结果。

### 4. 实测

接口：

```json
{"ok":true,"loggedIn":true,"vip":true,"musicPackage":true,
 "vipExpire":"2026-11-10","hires":false,
 "sampleId":2665904204,"sampleMaxBr":999000,
 "hiresPlayed":"lossless","cached":false}
```

界面：

- `out/settings-quality.png`：会员状态行 + 默认音质
- `out/settings-quality-dropdown.png`：`Hi-Res 无损（SVIP）` 灰色

选择拦截：从 `无损 FLAC`（index 3）连按 3 次方向下，`CB_GETCURSEL` 仍为 3。

### 5. 边界

| 情况 | 行为 |
|---|---|
| 未登录 | `standard` / `higher` 可用，其余置灰 |
| 有音乐包/黑胶 VIP | `exhigh` / `lossless` 可用 |
| 没有 SVIP | `hires` 置灰 |
| 找不到 `maxbr >= 900000` 的样本 | 不改动已有的 `hires` 结论 |
| 已保存 `hires` 但当前不可用 | 仍显示为选中（灰色），实际播放按服务端降级 |

### 6. 设置页界面缩放（2026-11-01）

「界面」页新增「界面缩放」：100% / 125% / 150% / 200%，写入
`necloud.ini` 的 `[ui] settings_scale`，重新打开设置生效。

实现要点：

- `Px(v)` 现在同时乘 `g_dpi` 和 `g_scale`（`MulDiv(v*g_scale, g_dpi, 9600)`）；
- 字体按同一比例放大 `lfMessageFont.lfHeight`；
- 修正了一处双重缩放：`BuildUi` 里按钮/状态栏原来把**像素值**传给
  `MakeControl`（内部又乘一次 `Px`），100% 时看不出来，150% 会把按钮挤出窗口。
  现在统一先换算回设计单位再传。
- Winamp 首选项内嵌页尺寸固定，`g_scale` 强制为 100。

实测：设为 150% 后窗口 476×429 → 711×629，字体与控件同步放大，
取消/保存按钮完整显示。

---

## 右键「添加到歌单」（2026-11-01）

### 1. 交互

歌曲行右键菜单：

```
收藏到「我喜欢的音乐」 / 取消收藏
──────────────
添加到歌单  ▸  迷核歌单
               <account>的2024年度歌单
               ...
```

只列**自己创建的歌单**（`subscribed == false`），收藏来的歌单不可写，
「我喜欢的音乐」已有独立收藏项，不重复出现。

添加成功后在视图状态栏显示 `已添加到「歌单名」`。

### 2. 实现

#### 2.1 服务端

| 端点 | 作用 |
|---|---|
| `GET /api/playlist/add?id=&song=` | 调用 `NeteaseClient::AddPlaylistTracks` |

失败返回 502 + `{"ok":false,"error":"..."}`。

同时给两个读接口加了强制刷新：

- `GET /api/playlists?force=1` → `Playlists(..., allow_cache=false)`
- `GET /api/tracks?...&force=1` → `PlaylistDetail(..., allow_cache=false)`

否则加完歌单后 5 分钟内的 weapi 缓存还是旧数据。

#### 2.2 客户端

- `BuildAddToPlaylistMenu()`：按 `g_playlist_order` 生成子菜单，
  命令 ID 从 `kMenuAddBase(0x400)` 起，索引映射到 `g_add_menu_ids`。
- 任务串 `pladd|<playlistId>|<songId>|<item>`，worker 里转成 HTTP。
- 成功后 `EnqueueJob("playlists|force")` 刷新树里的曲目数，
  并对该歌单的视图 `RequestTracks(item, true)` 强制重拉。

### 3. 验证（未改动任何歌单）

用「收藏来的歌单」做写入测试——它本来就不允许写入：

```
GET /api/playlist/add?id=14309626703&song=2665904204
→ 502 {"ok":false,"error":"playlist/manipulate/tracks failed, code=401:
       无权限操作歌单 ..."}

[server] playlist add pid=14309626703 sid=2665904204 ok=0
```

说明 HTTP → `NeteaseClient` → 音乐平台 的链路是通的，权限判断也正确。

菜单截图：`out/context-menu-playlist.png`、`out/context-menu-submenu.png`
（子菜单列出 7 个自建歌单，无收藏歌单）。


---

# 整曲预取与部分缓存（P1 / P2，2026-11-02）

## 1. 目标

把「上一首播完 → 下一首出声」之间的 1–2.5 秒压到接近 0：

| 段 | 内容 |
|---|---|
| 1 | 解析 CDN 直链 200–400 ms |
| 2 | 拉 song/detail 生成 ID3 200–400 ms |
| 3 | 连 CDN + 客户端缓冲 0.6–1.5 s |

## 2. P1：整曲落盘 + 栈式 LRU

```
%APPDATA%\Winamp\necloud_tracks\<songId>_<level>.bin
```

- 缓存键用**请求档位**（不是 CDN 实际生效档位），否则 hires 被降级成
  lossless 时永远命中不了。
- 淘汰复用 `cache::PruneDirectory`，`max_age_days = 0`：不按时间过期，
  只按最后写入时间（= 最后播放）从栈底删到 `prefetch_cache_mb` 以内。
- 命中时 `LookupPath` 刷新 mtime，等于把该条目顶到栈顶；常听的曲子
  因为反复被顶上去，不会被挤掉。
- `ServeSong` 命中缓存时完全跳过 CDN 解析，直接读盘。

触发：2 秒定时器里检查「正在播放 + 下一首是在线音频流 + 剩余 <
`prefetch_lead_seconds`」，投递到独立预取线程（不占主 worker）。

配置：

```ini
[playback]
prefetch=1
prefetch_lead_seconds=90
prefetch_cache_mb=512
```

## 3. P2：部分缓存拼接

下一首还没下完时，用 `.part` 的前缀 + CDN 尾部拼出连续响应：

```
[ID3 tag][.part 0..N][Range: N-]
```

关键点：

1. **先确认尾部能拿到 206，再发响应头**，避免发了一半接不上。
2. 前缀阈值按时间算：320k 取 256 KB（约 6.5 秒），无损取 512 KB（约 2 秒）。
3. 播放端接管后调用 `RequestCancel`，下载端在下次读循环退出，
   避免同一段字节被下载两遍。
4. `.part` 用 `FILE_SHARE_READ|WRITE` 打开，播放端才能边下边读。

## 4. 验证（字节级）

把完整缓存截成 2,000,000 字节的 `.part`，请求完整 `/s/`：

```
resp=8337772  full=8337645  tag=127
first_diff=-1  compared=8337645
```

三种 Range 边界全部逐字节一致：

| Range | 场景 | 结果 |
|---|---|---|
| 1000000-1999999 | 完全在前缀内 | 206 / 1,000,000 B / 一致 |
| 1900000-2100000 | 跨前缀边界 | 206 / 200,001 B / 一致 |
| 3000000-3999999 | 完全在尾部 | 206 / 1,000,000 B / 一致 |

边下边播：预取下到 5,963,776 字节时客户端接管，日志
`[prefetch] cancelled id=2679947742 written=5963776`，响应长度正确。

## 5. 1.0.1.1

- 两个 DLL 补了 `VERSIONINFO`，文件属性能看到 1.0.1.1
- 新增 `src/necloud/track_cache.{h,cpp}`
- P3（预取两首）、P4（纯内存模式）不做

---

# 1.0.1.2：喜欢的音乐「定位」

## 交互

「我喜欢的音乐」右上角多一个「定位」按钮，点击后把正在播放的那首滚到
列表垂直中间并选中。

## 实现

```cpp
RevealState RevealCurrentTrack(ViewState* view);
```

- 用 `IPC_GETLISTPOS` + `IPC_GETPLAYLISTFILEW` 拿当前曲目的 song id，
  不依赖标题（标题可能重复或被编辑）。
- 通过 `view->row_by_id` 找到可见行；找不到时区分「不在列表」和
  「被搜索过滤掉」两种失败原因。
- **不碰搜索框**：被过滤时只提示，不清空用户的搜索词。

居中：

```cpp
ListView_GetItemRect(row)   // 该行当前矩形
LVM_GETHEADER               // 表头高度
target_top = 表头 + (行区域高度 - 行高) / 2
LVM_SCROLL(0, item.top - target_top)
```

两个坑：

1. 列表控件**没有** `LVM_SETTOPINDEX`，必须用 `LVM_SCROLL` 按像素滚动；
2. 客户区包含表头，按整个客户区算中线会偏一行。

## 验证

```text
top_before = 0
top_after  = 90      // row 96, per_page 12, 期望 96 - 6 = 90
row        = 96
```

边界：靠近顶部的行会 clamp 到 0，不会滚出空白。

函数是通用的，后续给歌单详情 / 每日推荐 / 专辑详情加同样的入口只需几行。

---

# 维护基线：回归与发布检查

## 媒体库树 ID 约束

固定节点 ID 和节点父子关系集中在 `src/ml_necloud/tree_ids.h`。该头文件在
构建时执行编译期断言，检查固定 ID 不重复、父节点存在，且固定 ID 不落入
动态歌单/专辑 ID 区间。新增固定节点时，必须同时登记 ID 与父节点；禁止在
`ml_necloud.cpp` 中另行定义树节点 ID。

当前关键层级：

```text
NECloud
├─ 最近播放
│  └─ 最近一周
├─ 我创建的歌单
├─ 我收藏的歌单
├─ 收藏的专辑
└─ 账号与设置
```

## 每次发布的回归清单

| 范围 | 操作 | 预期结果 | 验证方式 |
|---|---|---|---|
| 构建 | 构建 `gen_necloud.dll`、`ml_necloud.dll` | 两个脚本均输出 `BUILD_OK` | 自动 |
| 媒体库树 | 展开「NECloud」「最近播放」「账号与设置」 | 最近一周仅在最近播放下；收藏歌单仍在根节点下 | 实机 |
| 账号与同步 | 已登录后刷新歌单；切换账号再刷新 | 创建/收藏分组与当前账号一致，无旧账号残留 | 实机 |
| 最近播放 | 打开「最近播放」和「最近一周」 | 全部最近记录与最近 7×24 小时记录分别显示，按播放时间倒序 | 实机；用带时间戳的接口响应辅助核对 |
| 歌曲操作 | 播放、切歌、喜欢/取消喜欢、加入歌单 | 播放目标正确；操作反馈和服务端状态一致 | 实机 |
| 播放缓存 | 开关本地缓存、触发缓存上限清理、预取下一首 | 缓存遵循配置上限；下一首预取不阻塞界面 | 自动接口检查 + 实机 |
| 歌词窗 | 拖动调整大小、滚轮浏览、双击跳转；切换 Modern 配色 | 多行布局正确，跳转定位正确，背景跟随主题 | 实机 |
| 皮肤响应 | 在 Classic 与 Modern 间切换并拖动窗口 | 操作期间无持续高 CPU 或明显输入卡顿 | 实机；必要时记录 stall 日志 |
| 部署 | 复制 DLL 后启动 Winamp | 部署文件哈希等于构建文件，进程加载路径指向 `Winamp\\Plugins` | 自动 + 进程检查 |

## 发布门槛

1. `git diff --check` 无空白错误。
2. 两个 DLL 构建成功；有改动的独立测试脚本也必须构建并运行。
3. 完成上表中受本次改动影响的回归项；未执行项明确记录为未执行。
4. 部署前备份同名 DLL；部署后核对 SHA-256 和 Winamp 加载路径。
5. 保留上一个可启动版本，遇到启动失败或核心流程回归时先回滚，再定位原因。

部署构建产物并在 Winamp 正在运行时自动正常退出、替换、核验及重启：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\deploy.ps1
```

仅替换文件、不重启（Winamp 未运行时也适用）：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\deploy.ps1 -NoRestart
```

## 模块边界观察

`src/ml_necloud/ml_necloud.cpp` 同时承载 Winamp 回调、媒体库树、视图、
任务队列和播放联动，体量较大且状态交叉；不要仅按行数拆分。优先保持
Winamp HWND 与媒体库回调留在插件入口，将可独立验证的数据定义或纯逻辑
（例如节点 ID 注册表）单独提取，并为每次抽取保留构建与回归检查。

`server.cpp` 负责本地 HTTP 路由，`netease.cpp` 负责音乐平台请求与数据解析；
`common/config` 和缓存模块由两个 DLL 共用，修改时必须同时构建两份 DLL，
并验证配置读取和缓存上限测试。尚未确认的边界问题记录为后续重构项，不以
大规模重排代码替代针对性修复。
