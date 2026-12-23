# pjournal-lvgl 使用说明

## 按键映射

这台机器的键盘是日文配列，部分按键在控制台键表里做了自定义映射。下面按按键本来的日文名称，列出它在这台机器上的作用。

### 自定义映射

- **menu**：打开快捷菜单；编辑区有选区时打开编辑菜单（等同于单击 Menu）
- **無変換**：Home：光标到行首，列表跳到第一项，输入法组字时上一页候选
- **変換**：End：光标到行尾，列表跳到最后一项，输入法组字时下一页候选
- **ひらがな**：PageDown：向下翻一页（ひらがな／カタカナ键，位于 変換 右侧）
- **半角/全角**：F11：终端中作为 tmux 的 prefix 键；其它界面打开 WiFi 电源开关

### PageUp

- **Ctrl+PageDown**：PageUp：向上翻一页

> menu 键在系统里仍然是左 Win，所以快捷菜单的「单击 Menu」就是按 menu。

> PageUp 改由 Ctrl+PageDown 触发，避免翻页和快捷菜单同时发生。

### 电源与休眠

- **电源键**：正常关机
- **合盖**：进入 warp 休眠

## 开始使用

pjournal-lvgl 是运行在 Linux 帧缓冲上的个人日记工具：写作、任务管理、大纲、灵感、AI 对话与终端都在这一个键盘界面里完成。

数据全部保存在本地；WebDAV 同步和 AI 功能需要联网，并在设置里填好账号。

### 快速开始

- **Ctrl+?/?**：随时打开本说明
- **Ctrl+Q**：退出程序，会先弹出确认框
- **Alt+I**：打开灵感面板
- **Alt+V**：剪贴板历史，保留最近 20 条

> 界面文字为中文；所有文本与文件均按 UTF-8 处理。

> 字体优先从 ~/.fonts 加载 TTF/OTF，可在设置里更换正文字体。

### 保存与恢复

日记按日期保存在设置里的「保存位置」，一天一篇，文件名由日期生成。

- **Ctrl+S**：立即保存当前内容

开启「自动保存」后，停止输入一段时间会自动落盘；「恢复草稿」会在异常退出后下次进入时提示恢复。

### 三种工作模式

设置→工作模式：个人日记（默认）、快捷编辑（F1-F10 编辑十个固定文件）、文件编辑（直接打开任意文件）。

## 主界面

首页上方是日历，下方是一排功能入口，最底部是状态栏。

写过日记的日期显示 ✓，已经过去但没有记录的日期显示圆点。

### 导航

- **← → / h l**：左右移动选中项
- **↑ ↓ / j k**：同样可以移动，到两端就停住
- **Enter**：打开选中的功能
- **Home / End**：跳到第一项 / 最后一项

### 功能入口

- **p**：提示写作：随机写作提示 + 编辑器
- **f**：自由写作：空白编辑器
- **m**：模板日记：按设置里的模板新建
- **v**：查看过往日记
- **w**：同步到 WebDAV
- **t**：写作计划（GTD）
- **o**：大纲写作
- **a**：问 AI：全屏对话
- **n**：浮墨笔记
- **c**：终端
- **s**：设置

### 状态栏

底部显示连续天数、总篇数、今日篇数；右侧是时间、电池与输入法状态。

> 周视图 / 月视图在设置→主页视图切换。

## 编辑器

编辑器支持 Markdown 实时渲染、标题折叠、查找替换、撤销重做、版本历史、AI 润色与剪贴板。

### 输入与光标

- **方向键**：移动光标
- **Shift+方向键**：选择文本（没在组字时）
- **Home / End**：行首 / 行尾
- **PgUp / PgDn**：上下翻页
- **Ctrl+Space**：开关输入法

### 编辑操作

- **Ctrl+S**：保存
- **Ctrl+A**：全选
- **Ctrl+C/X/V**：复制 / 剪切 / 粘贴
- **Ctrl+B/I/U/H**：选中文字加粗 / 斜体 / 下划线 / 高亮
- **Ctrl+@/^**：选中文字代码化 / 加删除线
- **Ctrl+Z**：撤销
- **Ctrl+R/Shift+Z**：重做
- **Alt+V**：剪贴板历史
- **Ctrl+/**：查找 / 替换
- **Ctrl+Y**：版本历史（日记模式下）
- **Ctrl+E**：文件面板（文件编辑时）

### Markdown

- **Ctrl+M**：即时开关 Markdown 渲染
- **Alt+Z**：折叠 / 展开当前标题（渲染开启时）
- **Ctrl+1-6**：把光标所在行设为 1-6 级标题
- **Ctrl+T**：下一行插入任务列表
- **Ctrl+-**：下一行插入无序列表
- **Ctrl+0**：插入有序列表
- **Ctrl+L**：把选区文字转为链接，光标移至括号内
- **Alt+O**：大纲目录（TOC）

支持标题、列表、任务、引用、分隔线、代码、粗斜体、删除线、高亮与链接；所有标记都按同宽替换，光标和选区保持对齐。

列表行回车自动续行：无序列表接同样的圆点，有序列表序号递增；空列表项回车结束列表。

### 查找与替换

- **Enter/Ctrl+Enter**：下一处 / 上一处
- **Tab**：切换查找与替换输入框
- **Ctrl+R**：替换当前匹配
- **Ctrl+A**：全部替换
- **Esc**：关闭面板

### 编辑模式与文字方向

设置→编辑模式：正常 / 打字机（光标行固定在屏幕中央）/ 聚焦（暗化非当前行）/ 打字机聚焦。

设置→文字方向：横排 / 竖排。竖排可另开参考线，样式分实线、虚线、点线。

### 智能功能

- **Ctrl+P**：生成写作提示（日记模式）
- **Ctrl+O**：AI 润色；有选区时只润色选区
- **Ctrl+W**：问 AI，带上当前选区或正文
- **Ctrl+F**：发送到 Flomo
- **Alt+W**：模板日记获取天气，填入 {{weather}}
- **单击Menu**：打开快捷菜单；有选区时打开编辑菜单

## 输入法

支持内置拼音与直连 rime（雾凇拼音）两种后端，在设置→输入法切换。直连 rime 的方案、模糊音等由设备上的 rime 配置决定。

### 开关与切换

- **Ctrl+Space**：开关输入法
- **Ctrl+Shift**：切换 rime 方案（直连 rime 时）
- **单按左 Shift**：临时英文模式
- **Shift+Space**：全角 / 半角切换
- **Ctrl+Shift+F**：简繁切换

### 候选操作

- **1-9**：直接选择对应候选
- **空格**：上屏首选
- **方向键 / - =**：上 / 下翻页（rime 由方案绑定 - 与 =）
- **Home / End**：竖排组字时上一页 / 下一页
- **Ctrl+D**：删除模式：下次上屏的候选从用户词库删掉

字母选字按键可设为关闭、Tab、左 Ctrl、左 Win、左 Alt、右 Alt、右 Win 或右 Ctrl。

### 竖排候选条

竖排时候选条贴着光标所在列竖着排；框顶固定不跳，高度按这一页真实的候选数收缩，不会再为空格候选白画整页。

- **参考线**：设置→竖排参考线，样式可选实线、虚线、点线

### 设置项

拼音模糊音、联想候选、整句候选、正文词优先、候选高亮和输入法字号都在设置里调整。

## 浏览与历史

主界面按 v 打开过往日记，列表按日期倒序，可以过滤和全文检索。

### 日记列表

- **↑ ↓ / j k**：选择条目
- **Enter**：查看
- **e**：编辑
- **h**：版本历史
- **d**：删除（需确认）
- **t**：日历日期筛选
- **/**：搜索：标题与首行实时过滤，Enter 做全文扫描
- **Ctrl+F**：发送到 Flomo
- **Esc / q**：返回

### 查看正文

- **↑ ↓ / j k**：滚动一行
- **PgUp / PgDn**：翻页
- **e**：编辑当前篇
- **h**：版本历史
- **q / Esc**：返回

### 版本历史

- **↑ ↓ / j k**：选择版本
- **Enter**：预览
- **r**：恢复此版本（需确认）
- **d**：删除此版本（需确认）
- **q / Esc**：返回

> 版本历史需要在设置里开启「历史版本」。

## 写作计划

分层任务管理：任务归属项目，可带优先级、状态、截止日期、情境与标签。

### 视图

- **1-5 / ← →**：切换视图

### 列表

- **↑ ↓**：上下移动
- **j / k**：上移 / 下移任务
- **h / l**：提升 / 降低层级
- **z / Z**：折叠 / 全部折叠展开
- **a / i**：添加任务 / 子任务
- **r**：重命名
- **Enter**：打开详情
- **空格**：切换完成状态
- **Shift+↑↓**：多选
- **d**：删除（多选时批量）
- **/**：筛选
- **c / t**：情境 / 标签管理
- **s**：摘要
- **A**：归档管理
- **n**：新建项目
- **?**：帮助

### 详情

- **↑ ↓**：选择字段
- **Enter**：编辑字段
- **空格**：切换状态 / 优先级
- **s**：摘要
- **Ctrl+Enter**：保存备注（编辑备注时）
- **Esc**：返回

### 通用

- **Esc / q**：返回 / 取消

## 大纲写作

以项目为单位组织标题树，可折叠、调整层级、加书签与标签，节点还能关联到文件。

### 项目列表

- **↑ ↓**：选择项目
- **Enter**：打开项目
- **n**：新建项目
- **d**：删除项目
- **Esc**：返回主界面

### 大纲列表

- **↑ ↓**：选择标题
- **a / i**：添加同级 / 子标题
- **r**：重命名
- **Enter**：详情面板
- **f**：关联文件并编辑
- **s**：摘要
- **d**：删除
- **c**：清除文件关联
- **Tab**：切换项目
- **/**：筛选标题
- **t / b**：标签 / 书签管理
- **m**：加 / 去书签
- **z / Z**：折叠 / 全部折叠
- **j / k**：上 / 下移动
- **h / l**：提升 / 降低层级
- **Ctrl+E**：导出 Markdown

### 详情面板

- **↑ ↓**：选择字段
- **Enter**：编辑字段
- **s / f**：摘要 / 关联文件
- **Esc**：返回

## 灵感与模板

### 灵感面板

- **Alt+I**：打开 / 关闭灵感面板
- **a**：添加
- **Enter**：编辑
- **k**：关键词
- **/**：检索
- **c**：复制到剪贴板
- **d**：删除
- **q / Esc**：返回

灵感保存在本地，可随时检索，或复制到编辑器和剪贴板历史。

### 模板日记

在设置→模板日记选择模板。模板放在 ~/Templates，进入时展开 {{date}}、{{weekday}} 等占位符。

- **m**：主界面打开模板日记
- **Alt+W**：获取当前天气（模板含 {{weather}} 时）

> 天气地区在设置里填写；离线时取不到天气，正文不受影响。

## AI 助手

通过 DeepSeek 提供写作提示、润色和问答，需要在设置里填写 Deepseek Key。

### 打开方式

- **a**：主界面全屏聊天
- **Ctrl+W**：编辑器内浮窗，带入当前选区或正文
- **Ctrl+P**：按个人设置生成写作提示
- **Ctrl+O**：润色全文或选区

### 聊天

- **Enter**：发送
- **PgUp / PgDn**：滚动对话
- **Ctrl+J**：新建会话
- **Ctrl+H**：显示 / 隐藏会话列表
- **↑ ↓ + Enter**：会话列表中选择并打开
- **d / n**：会话列表中删除 / 新建
- **Tab**：切换列表与输入焦点
- **Ctrl+L**：清空当前会话
- **Esc**：关闭

回答按 Markdown 渲染，问题与回答用不同的主题色区分；会话保存在内存里。

### 润色浮窗

- **Enter**：应用润色结果
- **R**：修改指令后重新润色
- **Esc**：取消

## 浮墨与终端

### 浮墨笔记

- **n**：主界面打开浮墨

登录后可浏览、搜索、编辑、加标签与回顾；Ctrl+F 在编辑器里发送当前内容。

- **↑ ↓ / j k**：上下移动
- **PgUp / PgDn**：翻页
- **Enter**：打开 / 确定
- **n / e / d**：新建 / 编辑 / 删除
- **p**：置顶 / 取消置顶
- **/**：搜索
- **t**：标签列表
- **y**：今日回顾
- **r**：同步 / 相关笔记
- **s**：设置
- **l / L**：邮箱登录 / Token 登录
- **h**：浮墨自己的帮助
- **Ctrl+S**：保存

### 终端

- **F10**：终端菜单：返回主菜单 / 设置 / 清屏 / 快捷键
- **Shift+↑↓**：回看输出
- **PgUp / PgDn**：发给 shell
- **Esc**：发给 shell

终端运行真实 PTY 和 shell，支持 256 色与六像素图形（sixel）。

### 文件管理

- **Ctrl+E**：文件编辑时打开文件面板
- **a / d / r**：新建 / 删除 / 改名
- **Enter**：编辑所选文件

设置→文件管理可启动浏览器访问的网页文件管理器，并可设置访问密码。

## 同步与设置

### WebDAV 同步

主界面按 w 打开同步页；先填写 WebDAV URL、用户名、密码和远程目录。

- **Enter**：开始同步

同步会把保存位置下的日记上传到远端目录；冲突以本地为准，操作前先确认内容。

### 设置

- **↑ ↓**：选择设置项
- **Enter**：进入 / 切换选项
- **Esc**：返回

外观：主题（10 套配色）、界面字号、文字编辑字号、输入法字号、正文字体和粗 / 斜体字体。

写作：工作模式、主页视图、保存位置、模板日记、天气地区、Markdown 渲染、首行缩进、行距、历史版本、自动保存、恢复草稿、文字方向、编辑模式。

账号：WebDAV、Deepseek Key、润色提示词、Flomo 邮箱 / 密码 / Token、个人经历与爱好。

设备：背光亮度、WiFi 开关与管理、输入法与模糊音、词库管理、文件管理密码、重新加载。

软件更新：包含「日记软件更新」和「词典更新」。进入后会读取 GitHub 最新 release，显示当前版本、远程版本（当前版本已是最新，或有更新）；有更新时自动下载并显示进度条，下载完成后自动替换对应程序并重启主程序。release 资产分别命名为 `pjournal-lvgl-<版本>-armv7` 与 `pjournal-dict-<版本>-armv7`。

### 主题

界面和 Markdown 渲染都跟随主题：黑底白字、白底黑字、高对比、纸质 Sepia、Solarized 暗 / 亮、Gruvbox 暗 / 亮、Nord、Dracula。

### WiFi

- **Tab**：扫描网络 / 已保存网络
- **r**：刷新
- **Enter**：连接 / 选择
- **d**：删除已保存网络
- **x**：断开
- **c**：重连

## 快捷键总表

### 全局

- **Ctrl+?**：帮助（本页）
- **Ctrl+Q**：退出程序
- **Alt+I**：灵感面板
- **Alt+V**：剪贴板历史
- **F1-F10**：快捷编辑模式下切换文件
- **F11**：终端外打开 WiFi 电源快捷开关
- **Esc / q**：返回上一级

### 编辑器

- **Ctrl+S**：保存
- **Ctrl+Z/R**：撤销 / 重做
- **Ctrl+A/C/X/V**：全选 / 复制 / 剪切 / 粘贴
- **Ctrl+/**：查找替换
- **Alt+Z**：折叠 / 展开标题
- **Ctrl+1-6**：当前行设为 1-6 级标题
- **Ctrl+T/-/0**：任务列表 / 无序列表 / 有序列表
- **Ctrl+B/I/U/H**：选中文字加粗 / 斜体 / 下划线 / 高亮
- **Ctrl+@/^/L**：代码化 / 删除线 / 链接
- **Ctrl+M**：Markdown 渲染开关
- **Alt+O**：大纲目录
- **Ctrl+E**：文件面板
- **Ctrl+Y**：版本历史
- **Ctrl+O/W**：AI 润色 / 问 AI
- **Ctrl+F**：发送到 Flomo
- **Ctrl+P**：生成写作提示
- **Alt+W**：获取天气
- **单击Menu**：快捷菜单（有选区时为编辑菜单）

### 输入法

- **Ctrl+Space**：开关输入法
- **Ctrl+Shift**：切换 rime 方案
- **Shift+Space**：全角 / 半角
- **Ctrl+Shift+F**：简繁切换
- **单按左 Shift**：临时英文
- **1-9 / 空格**：选候选 / 首选上屏
- **- = / Home End**：翻页
- **Ctrl+D**：从用户词库删除候选

## 编译说明

默认面向 ARMv7 目标设备（DM250/DM200），需要交叉编译工具链 `arm-linux-gnueabihf-gcc`。

纯静态构建（不启用直连 rime）：

```sh
cmake -S . -B build-arm \
  -DCMAKE_TOOLCHAIN_FILE=toolchain-armv7.cmake \
  -DPJOURNAL_TARGET_ARM=ON \
  -DPJOURNAL_STATIC=ON \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm -j
```

直连 rime 构建（动态链接设备上的 `librime`，需提供目标 rootfs）：

```sh
cmake -S . -B build-arm-rime \
  -DCMAKE_TOOLCHAIN_FILE=toolchain-armv7.cmake \
  -DCMAKE_SYSROOT=/home/ywz/void/rootfs \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm-rime -j
```

构建同时产出主程序 `pjournal-lvgl` 和独立词典程序 `pjournal-dict`。

本机 x86 构建与测试：

```sh
cmake -S . -B build-x86 -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-x86 -j
ctest --test-dir build-x86 --output-on-failure
```

部署到目标设备：

```sh
arm-linux-gnueabihf-strip build-arm-rime/pjournal-lvgl
arm-linux-gnueabihf-strip build-arm-rime/pjournal-dict
scp build-arm-rime/pjournal-lvgl root@192.168.50.251:/root/pjournal-lvgl.new
scp build-arm-rime/pjournal-dict root@192.168.50.251:/root/pjournal-dict.new
```

常用构建选项：

- `PJOURNAL_STATIC`：静态链接主程序（默认 ON；启用直连 rime 时自动关闭）
- `PJOURNAL_TARGET_ARM`：按 ARMv7 目标调优编译选项
- `PJOURNAL_RIME`：启用直连 librime 输入法后端（默认 ON）
- `PJOURNAL_FCITX5`：启用 fcitx5 后端（默认 ON）
- `PJOURNAL_YONG`：启用 yong 后端（默认 ON，需 `PJOURNAL_YONG_DIR` 指向 yong 源码树）
- `PJOURNAL_YONG_DATA`：目标设备上的 yong 数据目录（默认 `/root/yong`）
- `PJOURNAL_SYSROOT`：交叉编译时提供 glib/gio 与 librime 的目标 rootfs（默认 `/home/ywz/void/rootfs`）
- `PJOURNAL_RIME_INCLUDE_DIR` / `PJOURNAL_RIME_LIBRARY`：rime 头文件与动态库路径

## 使用环境变量

显示与输入：

- `PJOURNAL_FB`：帧缓冲设备路径，默认 `/dev/fb0`
- `PJOURNAL_WIDTH` / `PJOURNAL_HEIGHT`：显示分辨率，默认 `1024x600`
- `PJOURNAL_FB_FORCE_REFRESH`：设置后强制刷新帧缓冲
- `PJOURNAL_INPUT`：主键盘输入设备路径，默认 `/dev/input/event0`；未设置时优先走当前控制台 VT，否则用 evdev
- `PJOURNAL_INPUTS`：额外输入设备列表，默认 `/dev/input/event1`
- `PJOURNAL_TTY`：指定控制台 TTY 路径

外观与输入法：

- `PJOURNAL_FONT_DIR`：字体目录，默认先扫 `$HOME/.fonts`，为空时回退 `/usr/share/fonts`
- `PJOURNAL_BACKLIGHT`：背光设备路径，默认自动探测 `/sys/class/backlight/*`
- `PJOURNAL_RIME_USER_DIR`：rime 用户目录，默认 `$HOME/.local/share/rime`
- `PJOURNAL_RIME_SHARED_DIR`：rime 共享数据目录，默认 `/usr/share/rime-data`
- `PJOURNAL_YONG_DATA`：yong 数据目录，默认 `/root/yong`

网络与终端：

- `PJOURNAL_WLAN`：WiFi 网卡名，默认 `wlan0`
- `PJOURNAL_TERMINAL_SHELL`：终端使用的 shell
- `PJOURNAL_TERMINAL_CONFIG`：终端配置文件路径

常用运行示例（例如在本机测试时指定帧缓冲、键盘与无线网卡）：

```sh
PJOURNAL_FB=/dev/fb0 PJOURNAL_INPUT=/dev/input/event0 PJOURNAL_WLAN=wlan0 ./pjournal-lvgl
```

- `PJOURNAL_FB=/dev/fb0`：指定输出到哪个帧缓冲设备
- `PJOURNAL_INPUT=/dev/input/event0`：指定键盘输入设备；不设置时会自动优先使用当前控制台键盘
- `PJOURNAL_WLAN=wlan0`：指定 WiFi 管理所用的无线网卡接口

其他约定：模板日记位于 `~/Templates`，首次启动（目录不存在）时会写入内置模板。
