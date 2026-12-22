# 银河麒麟 V10 ARM64 桌面客户端测试虚拟机

用户入口是 Windows 构建目录的 `Start-Paracraft-Kylin-V10.cmd`。运行前先关闭使用同一块盘的 QEMU 实例。进入本地 530 示例世界后，用 WASD 移动，按住鼠标右键拖动转镜，空格跳跃，Esc 打开菜单。请先在游戏内保存作品，点宿主窗口右上角关闭并确认退出，等待虚拟机自动关机后再复制磁盘。关机请求不会替你保存游戏内的修改。

## 运行环境

- QEMU 使用两颗模拟的 Neoverse N1 CPU、3 GiB 内存和 VirGL。测试使用麒麟桌面 V10 SP1 内核、公开系统包和 Xorg。基础依赖按测试需要解包，未安装完整 UKUI。出现授权组件告警时应在有授权的正式系统上复核。输入回归使用 VirGL 窗口，独立安装与升级检查可以无窗口运行。
- X11 的唯一指针是 `virtio-tablet-pci`。Xorg 使用 evdev 的绝对模式，禁用自动添加输入设备，防止同一个鼠标还有一条相对位移通路。窗口黑边对应虚拟屏幕的上下各 40 像素。
- 键盘使用 `virtio-keyboard-pci` 与 libinput。这个最小系统没有桌面窗口管理器。`keyboard.py` 以普通用户身份在 X11 焦点或窗口变化时检查游戏窗口。关闭弹窗或重建窗口导致焦点落到桌面、PointerRoot 或 None 时，恢复到可见的 Paracraft 窗口。不会截获全局按键，不移动光标，也不从其他有焦点的应用夺取输入。正式桌面由自己的窗口管理器负责。
- 启动参数可加 `paracraft.world=Kylin18Workshop`，直接进入同一账号下已保存的本地作品。仅接受由英文字母、数字、下划线及连字符组成的单个目录名。未指定或未找到该世界时打开 530 示例。
- QEMU 用户态网络使用 IPv4 NAT，虚拟机使用 10.0.2.15、网关 10.0.2.2 和 DNS 10.0.2.3。未配置端口转发。只有虚拟网卡，不提供物理无线网卡和蓝牙直通。
- 6 GiB 虚拟盘 `vm-check/pc530-home.raw` 存放用户目录和系统可写层。固定的 `Image-v10` 与 `pc530-kylin-v10.cpio.gz` 提供启动内核、运行库和启动脚本。恢复备份时同时保留匹配的内核、启动镜像和虚拟盘。不能将空白系统盘替换到现有实例上。
- `play` 启动路径不格式化磁盘、不重新安装客户端。若管理员已设置单独的本地更新源，启动时先检查签名和版本。检查失败会写入 `live-play.log`，仍尝试启动已安装版本。正式机的更新策略见[更新器说明](../README.md#v10-自动更新测试)。

## 构建 Windows 输入窗口

在 `build-client/vm-check` 中用 64 位 .NET Framework 编译。将本目录的 `Start-Paracraft-Kylin-V10.cmd` 放到上层构建目录。请核对脚本中的启动镜像和数据盘文件名，避免使用旧版启动脚本绕过输入窗口。

```powershell
$source = (Resolve-Path '../../installer/linux/vm/ParacraftVM.cs').Path
& "$env:SystemRoot\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /codepage:65001 /optimize+ /target:winexe /reference:System.Windows.Forms.dll /reference:System.Drawing.dll /out:ParacraftVM.exe $source
```

Windows 窗口只向它启动的 QEMU 子进程发送前台输入。VirGL 负责显示，Xorg 的 `SWcursor` 把实际游戏指针合成到画面。QMP 使用子进程标准输入输出，按应答顺序发送按下与松开事件，鼠标移动只保留最新位置。失焦清空按键，失去鼠标捕获也释放鼠标按钮。启动时对 X11 主键盘应用 evdev 键位表，保证 PageUp、PageDown 和虚拟电源键的映射。确认关闭后通过虚拟电源键通知普通用户进程退出，再执行同步和关机。

## 复测窗口切换和 BaseContext

使用已有 `Kylin18Workshop` 世界的**关机 QCOW2 副本**。下面的测试临时启动独立窗口，网络限制为内部使用，磁盘写入随测试结束丢弃。测试在窗口内部送入按键消息并五次切换焦点，通过本机 Paracraft CLI 的 `run_npl_code` 和 `screenshot` 核对 NPL (Neural Parallel Language) 的 BaseContext 响应。正常启动镜像不含测试探针。

```powershell
python -B ../../installer/linux/vm/check_input.py input-run --disk pc530-v10-n18-verified.qcow2 --image pc530-v10-keys5.cpio.gz
python -B ../../installer/linux/vm/check_input.py input-run --verify-only
```

每次重跑请换一个输出名。检查人物前后左右移动、跳跃、Esc 菜单、Ctrl+F 查找、Ctrl+Shift+P 停止、Ctrl+G 两次切换模式、Ctrl+Alt+PageUp 和 PageDown 调节镜头。测试还覆盖按住修饰键失焦、右键拖动中切窗和退出写盘。游戏截图不包含 X11 系统光标，需结合 XFixes 记录和实际窗口核对小手。

## 重新构建启动镜像

以下步骤复用已有的可信 V10 测试底包。需要 Windows 上的 Python 3.10 或更高版本、支持 VirGL 的 QEMU、V10 ARM64 内核和基础 initramfs。构建目录 `build-client/vm-check` 中提供 `v10-base.cpio.gz`、`Image-v10`、`v10-metadata.json`、`v10-debs` 及 ARM64 版的 `v10focus` 和 `xptr`。元数据应来自已验证的麒麟仓库索引。构建脚本逐个复核所需系统包的 SHA-256。验证用公钥必须是从专用测试密钥导出的二进制公钥，禁止使用私钥文件。

在该目录中运行下列命令，其中 `roots.pem` 是可信公共 CA 证书集。输出不得覆盖已存在的镜像。只测试基础客户端时省略两个更新源参数。

```powershell
python -B ../../installer/linux/vm/build_overlay.py --ca-bundle roots.pem --test-channel --channel-key-sha256 $VerifiedKeySha256
```

本机离线测试源使用 `channel-2036.gpg` 和 `update-lab18/` 下的 `InRelease`、`Packages`、`Packages.gz`、n1.8 客户端及 `corrupt/InRelease`。最后一个文件用于拒绝篡改的签名。资源版本固定为 530.1，首次安装从 CDN 取得。单独核实导出公钥的指纹和 SHA-256，再设置 `$VerifiedKeySha256`。禁止复制签名私钥或从下载的仓库直接获取信任根。

## 本地密钥轮换

更新只在本机的 `file:/app/repo` 进行。新密钥从 2026-12-22 起有效至 2036-12-19 UTC，本轮 InRelease 有效至 2036-12-18 00:00 UTC。启用前应通过独立渠道核实公钥。启动镜像验证新索引的签名与摘要后，只替换原有的一日测试公钥或复用已配置的同一公钥。任意其他公钥和其他更新源保持原样。已有 n1.7 在过渡时可以使用启动镜像中的更新器。n1.8 使用安装在系统中的更新器。

下次升级需在本机准备新版本包并重新签署索引，以相同方式生成新的可信启动镜像。完全关机后使用新启动镜像和原数据盘，保留旧镜像及关机备份。不要运行 `initdrive`、重置磁盘或重新解压用户目录。此流程没有公网更新源。

## 重跑首次安装和升级

使用**单独的测试目录和全新空白虚拟盘**。保留正常启动器的 `paracraft=play`。第一次配置时，用 QEMU 的 `qemu-img create -f raw pc530-home.raw 6G` 在不存在同名文件的新目录中创建测试盘。仅在这次专用空盘初始化时，将启动参数改为 `paracraft=initdrive`。这个模式会在校验设备序列号、容量和空白盘头后格式化新盘。它通过 HTTPS 下载指定的 n1.6 ZIP，核对内置校验值、远端校验文件及两个 DEB，用 APT 安装后关机。已初始化但下载中断时，使用 `paracraft=install` 重试。

待上一轮完全关机，在同一测试目录按下列次序执行。每轮校验读取虚拟机串口日志，保存游戏画面。不要用日常作品所在的磁盘执行 `first` 或 `setupdates`。

```powershell
python -B ../../installer/linux/vm/check_guest.py first
python -B ../../installer/linux/vm/check_guest.py setupdates
python -B ../../installer/linux/vm/check_guest.py upgrade
python -B ../../installer/linux/vm/check_guest.py recheck
```

第一轮以 UID 1000 启动，实测光标坐标和焦点切换，然后创建世界模板副本、配置、模组、数据库和缓存文件。第二轮必须拒绝篡改的签名索引。第三轮开机自动执行本地更新。第四轮必须显示无需重复升级，并在游戏运行中推迟安装。各轮使用同一份逐文件校验记录。模拟环境结果不用于判定目标机的帧率。
