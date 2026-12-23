# NECloud for Winamp

支持第三方登录的 Winamp 插件。

https://github.com/user-attachments/assets/edd2962e-9388-4f1f-9058-64179a60f9c2

当前版本：**v1.0.1.5**

## 安装与首次使用

NECloud 是 Winamp 的媒体库插件。安装前，请确认已安装 **Winamp 5.666（32 位）**，并启用媒体库（Media Library）组件。

1. **获取插件。** 在 [最新版本发布页](https://github.com/lunat1c0215/necloud-winamp/releases/latest) 的 **Assets** 列表中，选择以 `NECloud-Winamp-` 开头的 ZIP 压缩包。标有 `Source code` 的文件是源代码，无需下载。
2. **定位安装目录。** 右键单击桌面上的 Winamp 快捷方式，选择「打开文件所在的位置」。在 `winamp.exe` 所在目录中打开 `Plugins` 文件夹。
3. **安装插件。** 完全退出 Winamp，解压下载的 ZIP 文件，将 `gen_necloud.dll` 和 `ml_necloud.dll` 直接复制到 `Plugins` 文件夹中。升级时请同时替换这两个文件。

   ![将两个 DLL 直接复制到与 winamp.exe 同级的 Plugins 文件夹](docs/install/plugin-files.svg)

4. **确认安装。** 重新启动 Winamp，打开「媒体库」。左侧「历史」下方出现新的音乐服务入口即表示插件已加载。

   ![媒体库导航示意：在历史下方找到新增入口](docs/install/media-library.svg)

5. **登录并播放。** 展开新增入口，进入「账号与设置」，双击登录项，按窗口提示完成登录。显示「已登录」后，打开「我喜欢的音乐」，双击歌曲即可播放。

   ![登录路径示意：先双击登录入口，再打开我喜欢的音乐](docs/install/sign-in.svg)


若未出现新增入口，请确认两个 DLL 文件均直接位于 `Plugins` 目录下，而非解压后生成的子文件夹中。

## v1.0.1.5

- 媒体库入口统一命名为「NECloud」，登录项改为「点击登录第三方账号」。
- 更新搜索框、歌词窗口和播放状态提示。已有账号与设置无需迁移。

## v1.0.1.4

- 新增下载管理，支持多选及当前列表下载、暂停、续传、重试和队列恢复。
- 新增下载设置，可保存封面、歌曲标签和 LRC 歌词，支持本地优先播放和自动入库。
- 媒体库显示登录状态；支持后台检查、休眠恢复检查及设置页手动检查。

## v1.0.1.3

- 歌词窗口支持多行显示、逐字效果、滚动浏览与双击定位，并可在首选项中配置字体、字号、对齐和主题。
- 最近播放增加「最近一周」视图。
- 媒体库「正在播放」节点改为展示当前播放列表，并支持定位当前播放曲目。
- 修复 Modern 主题切换时歌词主题配色未同步的问题，并改善旧版皮肤切换时的界面响应。

> 两个 DLL：`gen_necloud.dll`（登录 / HTTP 源 / 会话）与 `ml_necloud.dll`
> （媒体库树 / 列表视图 / 设置页）。

## 下载

- 在歌曲列表中右键选择「下载所选歌曲」或「下载当前列表」。支持多选；当前列表仅包含已加载且符合筛选条件的曲目。
- 「下载管理」可以查看进度、速度和剩余时间。右键暂停、继续或重试，双击已下载曲目播放。
- 「设置 → 下载」可调整目录、命名、并发、歌词、标签、封面、本地优先和自动入库。默认保存到系统音乐目录下的 NECloud 文件夹。
- 使用独立下载接口，以接口授权和返回的实际音质为准。任务按歌曲和所选音质去重；同名文件保留并自动编号。
- 队列存放在 necloud.ini 同目录的 necloud-downloads.json，不属于播放缓存。
- 运行 src\ml_necloud\build_download_test.bat 执行离线测试；加 live 或 live flac 参数可执行真实下载及续传测试，结果写在 out 下。

## 功能

- **登录**：扫码或账号密码，会话用 DPAPI 加密保存在本机
- **媒体库树**：我喜欢的音乐、每日推荐、私人 FM、最近播放、
  我创建的歌单、我收藏的歌单、收藏的专辑、在线搜索、账号与设置
- **原生播放**：内嵌 HTTP 源，支持 Range 拖动、ID3、封面，
  播放列表里显示「歌手 - 歌名」而不是 URL
- **私人 FM**：首批 9 首写入原生播放列表，播到尾部自动续接；
  右侧镜像列表可收藏、可定位；不修改用户的 shuffle / repeat 设置
- **收藏与歌单**：右键收藏单曲；右键「添加到歌单」只列自己创建的歌单
- **在线搜索**：单曲 / 专辑 / 歌单，分页滚动加载，专辑与歌单可进详情
- **音质**：标准 / 较高 / 极高 / 无损 / Hi-Res，按会员档位自动置灰
- **设置页**：缓存、播放、界面、诊断四组，并注册为 Winamp 首选项页
- **缓存**：接口响应、封面、直链、列表快照，都有容量与保留期上限
- **整曲预取**：当前曲目剩余 90 秒时提前把下一首下到本地，
  播放时直接读盘；缓存按「最后播放时间」栈式淘汰，常听的不容易被挤掉
- **定位当前曲目**：「我喜欢的音乐」右上角按钮，把正在播放的那首
  滚到列表中间并选中

## 构建

需要 Visual Studio 2022 Build Tools（x86）。

```bat
cd src\necloud
build.bat

cd ..\ml_necloud
build.bat
```

把产物复制到 Winamp 目录：

```text
src\necloud\gen_necloud.dll      -> <Winamp>\Plugins\gen_necloud.dll
src\ml_necloud\ml_necloud.dll    -> <Winamp>\Plugins\ml_necloud.dll
```

## 配置

首次运行会生成 `%APPDATA%\Winamp\necloud.ini`，设置页修改的就是这个文件。

关键项：

| 段 | 键 | 说明 |
|---|---|---|
| `[server]` | `port` | 本地 HTTP 端口，0 = 自动 |
| `[playback]` | `quality` | `standard` / `higher` / `exhigh` / `lossless` / `hires` |
| `[playback]` | `prefetch`、`prefetch_lead_seconds`、`prefetch_cache_mb` | 整曲预取开关 / 提前秒数 / 缓存上限 |
| `[cache]` | `max_mb`、`cover_max_mb` | 接口 / 封面缓存上限 |
| `[ml]` | `refresh_seconds` | 歌单树刷新间隔 |
| `[log]` | `level` | 0 debug / 1 info / 2 warn / 3 error |

日志在 `%APPDATA%\Winamp\necloud.log`，超过 2 MB 自动轮转。

## 目录

```text
src/necloud       gen 插件：登录、HTTP 源、音乐服务 API、会话
src/ml_necloud    ml 插件：媒体库树、列表视图、设置页、私人 FM
src/common        配置、缓存、直链缓存（两个 DLL 共用）
src/sdk           Winamp 插件 SDK 头文件
src/third_party   cJSON
tools             诊断脚本（树结构、压测、缓存试探等）
docs/DEVELOPMENT.md  开发记录：SDK 契约、逆向结论、逐项改动与验证数据
```

## 兼容性

- Winamp 5.666 x86
- 经典 2.x 皮肤与现代皮肤都可以用
- 经典皮肤尺寸只有 100% / 200%（Winamp 自身限制），
  现代皮肤可以直接拖边缘缩放

## 已知限制

- 私人 FM 的队列就是原生播放列表，切到别的歌单并播放后 FM 会话结束
- 播放行为不回写第三方账号的听歌记录（未实现 scrobble）
- 私人 FM 暂无「不喜欢」反馈
- Hi-Res 需要黑胶 SVIP；没有 SVIP 时该档位会置灰并在播放时降级

## 第三方

- `src/third_party/cjson`：cJSON，MIT
- `src/sdk`：Winamp 插件 SDK 头文件，版权归 Nullsoft / Winamp 所有，
  仅用于编译插件
