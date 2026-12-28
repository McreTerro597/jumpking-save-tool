# Jump King 存档点工具

为《Jump King》(Steam 64 位版) 制作的自定义存档点工具：**F1 记录当前位置、F2 瞬间回到存档点**，无需重启游戏。提供 C++ 原生版（推荐，速度快、零依赖）和 Python 版。

## 功能

- **F1**：记录当前位置为存档点（最多 2 个点；已有两点时新增会删除最早的点 1）
- **F2**：回到存档点，两点间来回切换，优先回最新点
- **F3**：手动重新定位坐标
- 检测到游戏启动自动播放提示音、自动定位坐标（游戏重启后也会自动重新锁定）
- 管理员权限检查 + UAC 提权、单实例保护、系统托盘 + 深色 DEBUG 窗口

## 用法

1. 双击 `JumpKingSavePoint_native.exe`（弹 UAC 点「是」）
2. 进入游戏画面后，工具自动锁定坐标并响提示音
3. 游戏里按 **F1** 打点、走开、按 **F2** 回到打点位置

> 首次运行会在 exe 同目录生成 `jumpking_exe_cfg.json`（保存坐标地址与存档点），无需手动创建。

## 文件说明

| 文件 | 说明 |
|---|---|
| `jumpking_native.cpp` | C++ 原生版完整源码（Win32 API，无第三方库） |
| `JumpKingSavePoint_native.exe` | 已编译好的原生 exe（约 344 KB，纯静态，仅依赖 Windows 系统 DLL） |
| `jumpking_exe_src.py` | 原 Python 版源码（功能相同，需 PyInstaller 打包） |
| `jumpking_save_tool.py` | 存档文件快照工具：监控 `combined.sav` 自动备份，防丢档 |

## 编译 C++ 版

需要 MinGW-w64 GCC（支持 C++17）：

```bash
g++ -O3 -std=c++17 -mwindows -municode -static -s -o JumpKingSavePoint_native.exe jumpking_native.cpp -luser32 -lgdi32 -lshell32 -lkernel32 -lwinmm -lpsapi
```

## 原理

Jump King 是 .NET Framework 游戏，玩家坐标对象在托管堆中的地址随每次启动变化，但其**地址低 16 位恒为 `0x2820`**。工具通过：
1. 扫描进程私有内存，找到低 16 位为 `0x2820`、读数合理且连续稳定的权威坐标锚点
2. 用该坐标值精确搜索全部稳定副本
3. F1 存坐标、F2 写回全部副本实现即时瞬移

游戏重启后锚点堆段基址会变，工具检测到新进程会自动重新定位，无需手动设置地址。

## 备注

仅用于单机游戏个人备份与辅助，请勿用于联机或违反游戏服务条款的场景。
