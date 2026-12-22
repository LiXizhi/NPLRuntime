@echo off
setlocal
cd /d "%~dp0vm-check" || exit /b 1
for %%F in ("ParacraftVM.exe" "qemu\qemu-system-aarch64.exe" "pc530-home.raw" "Image-v10" "pc530-kylin-v10.cpio.gz") do (
  if not exist "%%~F" (
    echo Missing %%~F. Keep the original VM directory and disk together.
    pause
    exit /b 1
  )
)
start "Paracraft V10" "ParacraftVM.exe" -name Paracraft-Kylin-V10-Online -M virt,gic-version=3 -cpu neoverse-n1 -accel tcg,thread=multi -smp 2 -m 3072 -nodefaults -no-reboot -display sdl,gl=on -device virtio-gpu-gl-pci,xres=1280,yres=800,max_outputs=1,max_hostmem=128M -device virtio-rng-pci -device virtio-keyboard-pci -device virtio-tablet-pci -netdev user,id=wan,ipv6=off -device virtio-net-pci,netdev=wan -drive if=none,id=home,file=pc530-home.raw,format=raw,cache=writeback -device virtio-blk-pci,drive=home,serial=PC530V10DATA -rtc base=utc,clock=host -serial file:live-play.log -monitor none -kernel Image-v10 -initrd pc530-kylin-v10.cpio.gz -append "console=ttyAMA0 rootfstype=ramfs rdinit=/init loglevel=4 panic=-1 random.trust_cpu=on paracraft=play"
if errorlevel 1 (
  echo Could not start the Paracraft VM. Close another instance using the same disk first.
  pause
  exit /b 1
)
