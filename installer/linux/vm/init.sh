#!/bin/sh
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin:/usr/sbin:/sbin
mount -t devtmpfs devtmpfs /dev
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t tmpfs tmpfs /run
mkdir -p /dev/shm /dev/pts /tmp/.X11-unix /tmp/run /run/udev/data /run/user/0 /run/dbus
chmod 1777 /tmp/.X11-unix /dev/shm /tmp
chmod 700 /tmp/run
mount -t tmpfs tmpfs /dev/shm
chmod 1777 /dev/shm
mount -t devpts devpts /dev/pts
hostname kylin
export LANG=C.UTF-8
export HOME=/root USER=root XDG_RUNTIME_DIR=/tmp/run
export LD_LIBRARY_PATH=/lib/aarch64-linux-gnu:/usr/lib/aarch64-linux-gnu:/usr/lib/aarch64-linux-gnu/pulseaudio:/usr/lib/aarch64-linux-gnu/blas:/usr/lib/aarch64-linux-gnu/lapack
export DISPLAY=:0 SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null
export LIBGL_DRIVERS_PATH=/usr/lib/aarch64-linux-gnu/dri
export PE_LINUX_FRAME_TRACE=0 DEBIAN_FRONTEND=noninteractive TERM=dumb
ulimit -c 0
finish() {
 echo "VM_RESULT=$1"
 sync
 poweroff -f
 sleep 10
}
fatal(){ echo "FAILED $*"; dmesg | tail -5; finish 1; }
cat /etc/os-release | head -5
uname -a
ln -snf dash /bin/sh
for m in virtio_input virtio-rng rtc-pl031 overlay;do insmod /$m.ko;done
sleep 1
utc=$(cat /sys/class/rtc/rtc0/since_epoch 2>/dev/null)
if [ -n "$utc" ] && [ "$utc" -gt 1700000000 ]; then
 date -s "@$utc"
else
 date -s @BUILDTIME
fi
date -u
mode=play
for p in $(cat /proc/cmdline); do case "$p" in paracraft=*) mode=${p#*=};;esac;done
echo "BOOT_MODE=$mode"
if [ "$mode" = pointertest ]; then
 export PATH=/usr/sbin:/usr/bin:/sbin:/bin
 mkdir -p /var/lib/dbus
 echo 'messagebus:x:103:103:dbus:/var/run/dbus:/bin/false' >>/etc/passwd
 echo 'messagebus:x:103:' >>/etc/group
 cd /app
 . ./next.sh
 finish 1
fi
[ -b /dev/vda ] || fatal "missing dedicated state drive"
serial=$(cat /sys/block/vda/serial)
[ "$serial" = PC530V10DATA ] || fatal "not a Paracraft data volume"
if [ "$mode" = initdrive ];then
 [ "$(cat /sys/block/vda/size)" = 12582912 ] || fatal capacity
 [ "$(dd if=/dev/vda bs=4096 count=1 2>/dev/null | sha256sum|cut -d' ' -f1)" = "$(dd if=/dev/zero bs=4096 count=1 2>/dev/null|sha256sum|cut -d' ' -f1)" ] || fatal not_blank
 /sbin/mke2fs -t ext4 -F -q -L PC530V10 -m 1 /dev/vda || fatal mkfs
 echo FORMAT_NEW_VOLUME_OK
fi
mount -t ext4 -o noatime /dev/vda /mnt || fatal mount
if [ "$mode" = initdrive ]; then echo PC530V10> /mnt/.volume; fi
[ "$(cat /mnt/.volume)" = PC530V10 ] || fatal "invalid volume marker"
for d in usr var etc lib; do
 mkdir -p /mnt/$d/upper /mnt/$d/work
 mount -t overlay overlay -o lowerdir=/$d,upperdir=/mnt/$d/upper,workdir=/mnt/$d/work /$d || fatal "overlay $d"
done
mkdir -p /mnt/home /mnt/release
mount -o bind /mnt/home /home || fatal home
echo PERSISTENCE_MOUNTED
df -h /mnt
ip link set lo up
ip link set eth0 up && ip addr add 10.0.2.15/24 dev eth0 && ip route add default via 10.0.2.2
echo "nameserver 10.0.2.3" > /etc/resolv.conf
printf 'passwd: files\ngroup: files\nhosts: files dns\n' >/etc/nsswitch.conf
export SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt
ip route
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
mkdir -p /var/lib/dbus /var/lib/dpkg/updates /var/lib/dpkg/parts /var/lib/dpkg/triggers /var/lib/dpkg/info /var/lib/apt/lists/partial /var/cache/apt/archives/partial /etc/apt/apt.conf.d /etc/apt/preferences.d /etc/apt/sources.list.d /etc/apt/trusted.gpg.d /etc/apt/auth.conf.d /etc/apt/keyrings /var/log/apt /home/player/run /tmp/apt
touch /etc/apt/sources.list /var/lib/dpkg/available /var/lib/apt/extended_states
[ -e /var/run ] || ln -s /run /var/run
mkdir -p /var/run/dbus
ln -sf /etc/machine-id /var/lib/dbus/machine-id
if ! grep -q '^player:' /etc/passwd;then
 echo 'player:x:1000:1000:Player:/home/player:/bin/sh' >> /etc/passwd
 echo 'player:x:1000:' >>/etc/group
 echo '_apt:x:101:65534:APT:/var/empty:/bin/false' >>/etc/passwd
 echo 'messagebus:x:103:103:dbus:/var/run/dbus:/bin/false' >>/etc/passwd
 echo 'messagebus:x:103:' >>/etc/group
fi
chown 1000:1000 /home/player /home/player/run
chmod 700 /home/player/run
cd /app
profile=/home/player/.local/share/paracraft-530
export profile
/usr/bin/dpkg --print-architecture
/usr/bin/dpkg-query -W -f='already installed ${Version}\n' paracraft-530 2>/dev/null
for f in /sys/class/input/event*;do echo "$f $(cat $f/device/name)";done
. ./actions.sh
