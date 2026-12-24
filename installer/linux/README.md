# 银河麒麟 V10 和 openKylin ARM64 的 Paracraft 530 测试包

本目录用于将**已核验的离线 530 测试包**转换为两个 Debian 软件包。Paracraft 从本地的示例世界启动，使用 NPL (Neural Parallel Language) 脚本。测试包关闭内置更新。它既不注册公共软件源，也不包含正式签名密钥。

安装用户请先读 ZIP 里的 `INSTALL.txt` 和[本地安装与升级](#本地安装与升级)。先运行 `cat /etc/os-release`、`dpkg --print-architecture`、`ldd --version` 和 `glxinfo -B`。离线包里的 `INSTALL.txt` 列有该版本的准确安装命令。两个系统的客户端须分渠道发布，资源包相同。

| 系统和桌面 | 参数 | 运行库基线 | 网页组件 |
| --- | --- | --- | --- |
| 银河麒麟桌面 V10 SP1 ARM64，X11 | `--target kylin-v10` | glibc 2.31、Boost 1.71、OpenSSL 1.1、SDL 2.0.10、Python 3.8 | `libwebkit2gtk-4.0-37` |
| openKylin 2.0 SP1 ARM64，X11 | `--target openkylin`（默认） | glibc 2.38、Boost 1.74、OpenSSL 3、Python 3.9 及以上 | `libwebkit2gtk-4.1-0` |

V10 验证环境由[麒麟软件 10.1 ARM64 仓库](https://archive.kylinos.cn/kylin/KYLIN-ALL/dists/10.1/InRelease)的内核和运行库组装，使用 Xorg 和 VirGL。未安装完整 UKUI 桌面，精简系统有授权组件告警。安装包只包含 Paracraft 测试文件，正式部署前需在目标机的授权系统及其显卡驱动上验证。V10 版默认使用 1280 × 720 窗口。升级时保留用户改过的窗口设置。

## 生成软件包

在可信构建机上用 Python 3.9 或更高版本运行。输入包的根目录应为 `Paracraft-openKylin-arm64/`，包含 ARM64 客户端、NPL 脚本、资源清单和逐文件 `SHA256SUMS`。发布人需从可信渠道核验外层归档和内容授权。逐文件清单只能检查一致性。

```sh
python3 -B installer/linux/test_packaging.py -v
python3 installer/linux/build_debs.py \
  build-client/Paracraft-openKylin-arm64-530-n1-gpu.tar.gz build-client/openkylin-530-gpu \
  --version '0.5.30~n1.3' --resource-version 530.1 --bundle
```

- `paracraft-530` 包含引擎、NPL、内置模组、配置模板、桌面入口和启动器。发行时用 `--maintainer` 填写维护方名称和邮箱。
- `paracraft-530-resources` 只含本地示例所需的公共缓存数据。客户端精确依赖对应的资源版本。每次变更客户端都要递增客户端版本。如果资源包 SHA-256 改变，同时递增资源版本。禁止复用已有版本号发布其他内容。
- 构建工具会核对 ARM64 标识和 Boost、OpenSSL、JPEG 库名称。仍须在目标系统用 `ldd /usr/lib/paracraft-530/ParaCraftSDL2` 检查依赖并实际进入世界。
- 加 `--bundle` 时额外生成 `paracraft-530_0.5.30~n1.3_arm64.zip` 和相应的 `.zip.sha256`，只收录本次的两个软件包、校验文件、说明和帧时间统计工具。通过可信渠道提供校验值，接收方在解压前用 `sha256sum -c ./*.zip.sha256` 检查。只发布到 APT 源时可省略此参数。

## 生成银河麒麟 V10 包

用 V10 ARM64 原生工具链或对应的交叉编译 sysroot 构建 Release 版 OpenGL 客户端。依赖使用 V10 的开发包，包含 SDL2、Boost、OpenSSL、curl、JPEG、GLib、OpenAL、Fontconfig、PNG 和 bzip2。构建示例假设已将该二进制放入下列目录。底包提供共用脚本和资源，构建工具会核对清单后替换引擎和指定的 NPL 文件。

```sh
python3 installer/linux/build_debs.py \
  build-client/Paracraft-openKylin-arm64-530-n1-gpu.tar.gz build-client/kylin-v10-update-lab \
  --target kylin-v10 --version '0.5.30~n1.8.kylin10' --resource-version 530.1 \
  --binary build-client/galaxy-v10/bin/ParaCraftSDL2 \
  --npl-root ../paracraft_script --script script/apps/Aries/main_loop.lua --public --bundle
```

向外分发 530 预览包时使用 `--public`。此参数仅在打包副本里移除内部构建工具、部分测试脚本和已知示例凭据。它无法判断任意新增文件的内容。发布前仍要复核压缩包和两个 DEB 的实际内容、检查敏感信息并在目标系统中启动。早期内部测试包请勿直接分发。

## 发布引擎或 NPL 补丁

单实例支持需要同时更新 SDL 和登录脚本。当前启动器默认复用同一用户的主窗口，传 `multipleinstance=true` 可另开窗口。首次从旧底包升级单实例功能时，在 `--binary` 和 `--npl-root` 之外一并列入以下文件。

```sh
--script script/apps/Aries/Creator/Game/Login/MainLogin.lua \
--script script/apps/Aries/Creator/Game/Login/UrlProtocolHandler.lua \
--script Mod/WorldShare/cellar/Common/LoadWorld/CommonLoadWorld.lua
```

启动器在 `--forward-args` 前放入仅供首次启动的配置。新版 SDL 默认按启动器传入的 `waitforcommandline=true` 等待登录脚本注册监听器。若临时搭配未提供 `CommandLineReady` 的旧脚本排查问题，启动主窗口时传 `waitforcommandline=false`，并在客户端就绪后再试转交。旧脚本不支持新的文件路径处理。

若公共资源和目录结构没有变化，可以在同一份可信底包上指定新的引擎或 NPL 文件。下面示例从上一份测试归档重建 GPU 蒙皮版。路径以两个仓库相邻检出为例。仅更新脚本时去掉 `--binary`，仅更新引擎时去掉 `--npl-root` 和所有 `--script`。

```sh
python3 installer/linux/build_debs.py \
  build-client/Paracraft-openKylin-arm64-530-n1.tar.gz build-client/openkylin-530-gpu \
  --version '0.5.30~n1.3' --resource-version 530.1 \
  --binary build-client/kylin-arm64/bin/ParaCraftSDL2 \
  --npl-root ../paracraft_script \
  --script script/apps/Aries/main_loop.lua \
  --script script/ide/System/Scene/Cameras/Camera.lua
```

每个 `--script` 对应一个相对路径。完整列出本次发行相对于底包的所有 NPL 变更。删除文件、更新网页或替换公共资源时重新制作经核验的完整归档。构建工具在同一输出目录检测版本号冲突。跨目录构建也要比对已发布版本的校验和。资源包字节相同时，复用仓库已有文件。

## 本地安装与升级

退出所有正在运行的实例。在软件包目录用可信来源提供的校验值核对两个文件。离线主机需已具备依赖或可以访问本地的系统软件源。

```sh
sha256sum -c ./*.deb.sha256
# 在干净的 ZIP 解压目录中，确认只有配套的两个 deb
sudo apt install ./paracraft-530-resources_*_all.deb ./paracraft-530_*_arm64.deb
paracraft-530 --version
paracraft-530
```

从桌面菜单也能启动。不要用 sudo 运行游戏。升级时对新版本的文件执行同样的 `apt install ./文件名.deb`。若资源版本不变，只需传入新版客户端。用 `dpkg --verify paracraft-530 paracraft-530-resources` 检查安装内容。命令行的 `--qa` 为本机调试选项，正常使用时省略。

`/usr/lib/paracraft-530` 和 `/usr/share/paracraft-530` 由 dpkg 管理。普通用户的目录是 `${XDG_DATA_HOME:-$HOME/.local/share}/paracraft-530`。首次运行复制公共缓存和初始配置，程序和内置模组通过符号链接读取。程序升级时只替换仍与上版模板一致的默认配置。已修改配置、世界和用户模组留在用户目录中。用户文件与内置链接重名时，启动器会报出冲突路径，备份后改名即可。卸载软件包也保留用户数据。旧版免安装目录独立存在，退出并备份后按需迁移作品和设置，不要把旧程序目录整体拷过去。

## V10 自动更新测试

从 `0.5.30~n1.7.kylin10` 本地测试版起，客户端 DEB 提供 `/usr/sbin/paracraft-530-update` 和 systemd 服务、定时器。默认不信任任何源，也不自动启用定时器。公开的 n1.6 ZIP 不含此更新器。第一次启用时应先退出所有客户端，在测试机单独安装带更新器的 DEB。资源版本仍为 530.1 时无需重复安装资源。

管理员将经过独立验证的仓库公钥放在 `/etc/paracraft-530/updates/channel.gpg`，将单个 HTTPS 地址或绝对的 `file:/` 地址写入同目录的 `source`。使用下文的平面 APT 仓库格式，不要写整行 `deb`，不要加入令牌。目录和文件须归 root 所有，目录可遍历、公钥可读，组和其他用户不可写。密钥只对这一更新流程生效。正式环境不得使用虚拟机的临时测试密钥。

在带 systemd 的测试机上准备好本地仓库和公钥后，可按下例验证。仅在上一步签名验证成功、目标包版本和来源正确时启用定时器。

```sh
sudo install -d -m 0755 /etc/paracraft-530/updates
sudo install -m 0644 ./channel.gpg /etc/paracraft-530/updates/channel.gpg
printf '%s\n' 'file:/srv/paracraft-530/v10' | sudo tee /etc/paracraft-530/updates/source
sudo /usr/sbin/paracraft-530-update
paracraft-530 --version
sudo systemctl daemon-reload
sudo systemctl enable --now paracraft-530-update.timer
systemctl list-timers paracraft-530-update.timer
journalctl -u paracraft-530-update.service
```

定时器每天检查，客户端在运行时推迟到下次检查。下载期间若启动游戏，安装前的共享锁检查会再次拦截更新。安装期间启动器会提示稍后重试。停用时执行 `sudo systemctl disable --now paracraft-530-update.timer`，等待已开始的安装结束。没有 systemd 的测试客体只在开机时执行相同的更新程序。

更新器为每次检查创建独立索引，要求有效的签名 InRelease。HTTPS 和普通本地源的索引有效期最长七天。即使包没有变化，维护者也需在过期前重新签发索引。更新前模拟 APT 操作，拒绝卸载或更改其他软件包。仅升级已安装的客户端及其必要资源，不能用它来安装系统依赖。签名、下载或依赖解析失败时，检查定时器日志并保留当前版本。断电等原因造成的 dpkg 中断需要管理员检查并修复，程序不修改用户作品和配置来处理故障。

n1.8 支持固定的离线快照。仅当管理员为 `file:` 仓库在上述配置目录设置了 `snapshot.sha256`，更新器才允许该份 InRelease 的有效期最长达 3650 天。文件只含 64 位小写十六进制 SHA-256，权限要求与公钥相同。签名、签名密钥的有效期、索引的 Valid-Until 和摘要都需要通过检查。切换快照时必须通过可信介质同时更新摘要。无需固定时应由管理员撤销此文件，恢复七天策略。不要为滚动更新源配置固定快照。参见[虚拟机的本地密钥轮换与验收](vm/README.md)。

## 真机帧时间复测

在实际的飞腾或鲲鹏机器上记录系统版本、CPU 型号、显卡和 `glxinfo -B` 输出。保持默认调度与相同驱动。每轮从全新客户端进程启动，确认窗口为 1280 × 720、保持前台，等待区块加载完成，再进行至少 40 秒的连续行走和转镜。用相同路线重复三次，在下一次启动前保存当轮的游戏日志。

```sh
PE_LINUX_FRAME_TRACE=1 paracraft-530 linuxframestats=true
# 每次退出后保存独立日志，依次命名为 run1.txt、run2.txt、run3.txt
cp "${XDG_DATA_HOME:-$HOME/.local/share}/paracraft-530/log.txt" run1.txt
python3 frame_report.py --last 6 run1.txt run2.txt run3.txt
```

脚本随离线 ZIP 一起提供，只读取本地日志。每轮取最后六个完整的 120 帧窗口，测试结束应直接退出，避免把长时间静止算进移动结果。若要统计从启动到退出的全部窗口，去掉 `--last 6`。平均 FPS 按帧数除以时间计算。关注最低窗口帧率、各窗口 P95 范围、超过 40 毫秒的次数和视距变化。分阶段采样包括验证命令，`nplMain`、`characters` 等是子项，不能与所属阶段相加。

开启分阶段计时后，`presentation` 统计前台 30 FPS 下每 120 个交换间隔中的慢帧。对每个超过 40 毫秒的间隔，`workOver30` 表示绘制前后及更新合计超过 30 毫秒，`waitLate4` 表示提交队列及等待超过计划 4 毫秒以上，`swapOver8` 表示交换超过 8 毫秒。同一帧可能满足多个条件。时间窗口和引擎帧数统计各自独立。

## 持续发布到受控 APT 源

先在测试机用相同的发布产物验证首次安装、升级及回退。使用受控的仓库签名密钥，保持私钥只在签名服务中。以下是创建平面仓库快照的例子，依赖 apt-utils 和 GnuPG。将通过验收的两个包放进一个空的暂存目录，在该目录运行。

```sh
set -eu
: "${SIGNING_FINGERPRINT:?set the release key fingerprint}"
apt-ftparchive packages . > Packages
gzip -n -c Packages > Packages.gz
apt-ftparchive -o APT::FTPArchive::Release::Origin=Paracraft \
  -o APT::FTPArchive::Release::Label=Paracraft release . > Release
gpg --local-user "$SIGNING_FINGERPRINT" --clearsign -o InRelease Release
gpg --local-user "$SIGNING_FINGERPRINT" -abs -o Release.gpg Release
gpg --export "$SIGNING_FINGERPRINT" > paracraft-archive-keyring.gpg
```

在受控 HTTPS 地址按架构和发行版分渠道发布。先同步带版本号的包，再原子切换索引，保留上一版本和旧索引引用的文件。安装机通过可信渠道验证公钥指纹后将公钥放到 `/etc/apt/keyrings/paracraft.gpg`，权限 0644。在 `/etc/apt/sources.list.d/paracraft.list` 中使用下方示例。替换占位域名后再使用。

```text
deb [arch=arm64 signed-by=/etc/apt/keyrings/paracraft.gpg] https://packages.example.invalid/kylin/v10sp1/arm64/ ./
```

```sh
sudo apt update
apt-cache policy paracraft-530
sudo apt install paracraft-530
# 以后检查和升级已安装的客户端
sudo apt update && sudo apt install --only-upgrade paracraft-530
```

无人值守升级需要管理员为该仓库单独配置策略、维护窗口和回退机制。学校机房可在客户端退出后分组推送，先在少量机器确认世界加载、WebView、BLE 和帧时间。若需回退，先备份用户目录，使用保存的上一版客户端和匹配资源包执行 `sudo apt install --allow-downgrades ./旧客户端.deb ./匹配资源.deb`。程序回退不会撤销世界文件格式迁移。确认兼容后再打开已有作品。

APT 的验证流程见 [apt-secure](https://manpages.debian.org/bookworm/apt/apt-secure.8.en.html)、[sources.list](https://manpages.debian.org/bookworm/apt/sources.list.5.en.html) 和 [apt-get](https://manpages.debian.org/bookworm/apt/apt-get.8.en.html)。
