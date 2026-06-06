# TJ16 Touchscreen 说明

[English](README_en.md)

这是一个给联想[天骄16一体机](https://item.lenovo.com.cn/product/1022310.html)作为 macOS 外接显示屏时触摸功能的软件。这个显示器是ELAN制造的。它不会把外接屏真正变成 macOS 原生触摸显示器，但可以读取触摸屏的 HID 数据，并在对应显示器上模拟鼠标点击、拖动、双指滚动和部分系统手势。

已知适配的触摸设备信息：

- USB Vendor ID: `0x04f3`
- USB Product ID: `0x2f05`
- 设备名称：`ELAN Touchscreen`
- 已测试最大触控点数：10 点

## 功能

支持的输入映射：

- 单指：左键点击 / 拖动。
- 双指：右键点击 / 滚动，需要开启 `--two-finger` 或 app 菜单里的双指选项。
- 三指 / 四指系统手势：需要开启 `--system-gestures` 或 app 菜单里的系统手势选项。

系统手势映射：

- 三指 / 四指上滑：打开 Mission Control。
- 三指 / 四指下滑：发送 `Control-Down`，对应“应用程序窗口 / App Expose”。
- 三指 / 四指左滑：发送 `Control-Left`，切换到左侧 Space。
- 三指 / 四指右滑：发送 `Control-Right`，切换到右侧 Space。
- 三指 / 四指捏紧：打开 Launchpad；新版本 macOS 会尝试打开 `Apps`。
- 三指 / 四指放开：发送 `F11`，用于显示桌面。

这些都不是 macOS 原生触控板手势，而是通过鼠标事件、快捷键和系统应用模拟出来的。

## 编译

编译命令行工具：

```sh
make
```

生成的二进制文件在：

```sh
.build/tjtouch
```

编译菜单栏 app：

```sh
make clean
make app
```

生成的 app 在：

```sh
.build/TJTouch.app
```

打开 app：

```sh
open .build/TJTouch.app
```

如果需要同时支持 Apple Silicon 和 Intel Mac，可以编译 universal 版本：

```sh
make clean
make app ARCHFLAGS="-arch arm64 -arch x86_64"
```

菜单栏 app 目标兼容 macOS 10.13 或更新版本。

## 菜单栏 App

打开 `.build/TJTouch.app` 后，菜单栏会出现 `TJ` 图标。菜单里可以：

- 启动 / 停止触摸桥接。
- 请求权限。
- 选择显示器，或者使用 `Auto` 自动选择最可能的触摸屏。
- 开启双指右键和滚动。
- 开启系统手势。
- 设置 app 打开时自动启动触摸桥接。

app 内部会携带原生 helper：`TJTouch.app/Contents/Resources/tjtouch-helper`。它不是内核扩展，也不是 DriverKit 驱动，所以卸载时删除 app 即可。

## 命令行用法

检查或请求 macOS HID 权限：

```sh
.build/tjtouch access
```

列出当前显示器和对应的 `--display` 编号：

```sh
.build/tjtouch displays
```

列出匹配的 ELAN 触摸设备：

```sh
.build/tjtouch list
```

查看触摸屏原始输入报告：

```sh
.build/tjtouch probe
```

启动触摸映射：

```sh
.build/tjtouch run
```

常用参数：

```sh
.build/tjtouch run --display auto
.build/tjtouch run --display 1
.build/tjtouch run --display 1 --invert-x
.build/tjtouch run --display 1 --invert-y
.build/tjtouch run --display 1 --invert-x --invert-y
.build/tjtouch run --display 1 --two-finger
.build/tjtouch run --display 1 --two-finger --system-gestures
.build/tjtouch run --display 1 --two-finger --system-gestures --verbose
```

`--display auto` 会自动选择显示器。策略是：单屏直接选单屏；多屏优先选非主屏；多个非主屏时按触摸屏比例和显示器比例做一个启发式匹配。这个判断不是 macOS 原生绑定关系，如果自动选错，可以在 app 菜单里手动选择显示器。

## 权限

macOS 会按“启动这个程序的进程身份”管理权限。也就是说，从 Terminal 运行、从 VS Code/Codex 运行、从 app 运行，可能会被 macOS 当成不同程序。

菜单栏 app：

1. 打开 `.build/TJTouch.app`。
2. 点击菜单里的 `Request Permissions`。
3. 按系统提示授予权限。

可能需要开启：

- 系统设置 > 隐私与安全性 > 输入监控
- 系统设置 > 隐私与安全性 > 辅助功能
- 系统设置 > 隐私与安全性 > 自动化 > System Events

本地编译、未签名的 app 可能会在“辅助功能”里出现两个条目：`TJTouch.app` 和 `TJTouch.app/Contents/MacOS/TJTouch`。这是 macOS TCC 身份识别的常见现象。按系统弹窗提示授权对应条目即可。

命令行：

`probe` 需要输入监控权限：

1. 打开系统设置。
2. 进入隐私与安全性 > 输入监控。
3. 给你用来运行 `.build/tjtouch` 的终端 app 授权。
4. 重启这个终端 app。

`run` 还需要辅助功能权限：

1. 打开系统设置。
2. 进入隐私与安全性 > 辅助功能。
3. 给同一个终端 app 授权。
4. 重启这个终端 app。

如果仍然看到：

```text
IOHIDManagerOpen failed: 0xe00002e2
```

说明 macOS 仍然拒绝当前进程读取 HID 输入。请用同一个终端运行：

```sh
.build/tjtouch access
```

然后根据系统设置里的提示授权。

## 常见问题

### 触摸坐标反了怎么办？

尝试：

```sh
.build/tjtouch run --display 1 --invert-x
.build/tjtouch run --display 1 --invert-y
.build/tjtouch run --display 1 --invert-x --invert-y
```

### 自动选择显示器不对怎么办？

先看显示器列表：

```sh
.build/tjtouch displays
```

然后手动指定：

```sh
.build/tjtouch run --display 1
```

或者在菜单栏 app 里选择 `Display` 下的具体编号。

### app 里的系统手势不生效怎么办？

确认已经在 app 菜单里开启 `System Gestures`，并且授权了：

- 辅助功能
- 自动化 > System Events

如果之前刚改过权限，退出并重新打开 app：

```sh
pkill TJTouch
open .build/TJTouch.app
```

### 双指滚动或多指手势误触怎么办？

可以先用命令行 verbose 模式观察识别结果：

```sh
.build/tjtouch run --display 1 --two-finger --system-gestures --verbose
```

如果坐标、方向、触发距离不适合你的屏幕，可以在 `src/tjtouch.c` 里调整阈值，例如：

- `TWO_FINGER_TAP_MOVE_LIMIT`
- `TWO_FINGER_SCROLL_STEP`
- `SYSTEM_GESTURE_TRIGGER_DISTANCE`
- `SYSTEM_PINCH_TRIGGER_DISTANCE`

## 图标

app 图标和菜单栏图标从 `image.png` 生成，生成后的资源位于：

```text
packaging/assets/
packaging/TJTouch.iconset/
```

菜单栏图标是 macOS template 图标：浅蓝色主体会变成系统菜单栏颜色，黄色线条会被挖空为透明。

## 当前实现说明

这个项目走的是用户态 HID 路线：读取 ELAN 触摸屏上报的数据，再用 CoreGraphics / System Events 模拟鼠标和快捷键。它不安装系统驱动，不修改系统内核，也不能让所有 macOS app 认为这是一块原生多点触控屏。

## 致谢

这个项目的大部分代码是在 Codex 的帮助下设计、实现和反复调试完成的。感谢 Codex 一起处理 macOS 权限、HID 报告解析、手势调试、菜单栏 app 封装和各种细节问题。
