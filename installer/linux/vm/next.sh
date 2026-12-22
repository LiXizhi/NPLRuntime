if [ "$mode" = inspect ];then
 df -h /mnt; ls -l /etc/apt/keyrings
 [ -x /usr/bin/paracraft-530 ] && paracraft-530 --version
 finish 0
fi
cp /app/xorg.conf /tmp/pc-xorg.conf
for f in /sys/class/input/event*; do
 dev=/dev/input/$(basename "$f")
 name=$(cat "$f/device/name")
 id=$(cat "$f/dev")
 case "$name" in
 *[Kk]eyboard*) kind=KEYBOARD;echo E:ID_INPUT_KEY=1 > /run/udev/data/c$id;;
 *[Tt]ablet*) kind=MOUSE; test "$(cat "$f/device/capabilities/abs")" != 0 || fatal "not an absolute tablet";;
 *)continue;;
 esac
 printf 'E:ID_INPUT=1\nE:ID_INPUT_%s=1\nI:1000000\n' "$kind" >> /run/udev/data/c$id
 sed -i "s|$kind""PATH|$dev|g" /tmp/pc-xorg.conf
done
grep -Eq '(MOUSE|KEYBOARD)PATH' /tmp/pc-xorg.conf && fatal missing_input
for m in drm drm_kms_helper ttm virtio-gpu;do insmod /$m.ko;done
sleep 1
dbus-daemon --system --fork
export SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR=0
/usr/lib/xorg/Xorg :0 vt1 -config /tmp/pc-xorg.conf -noreset -novtswitch -nolisten tcp -ac -logfile /tmp/Xorg.log >/tmp/xlog 2>&1 &
xpid=$!
for tick in $(seq 1 35); do
 sleep 1
 test -S /tmp/.X11-unix/X0 && break
 kill -0 "$xpid" || break
done
chmod 666 /dev/dri/* 2>/dev/null
xinput list
# The V10 core keyboard can keep its initial "base" map even when
# the libinput device reports evdev. Apply it to the X11 master as well.
setxkbmap -rules evdev -model pc105 -layout us || fatal xkb
echo KEYBOARD_EVDEV_READY
grep -Ei 'SWcursor|Absolute|[Tt]ablet|driver.*mouse|evdev: mouse|\(EE\)' /tmp/Xorg.log|tail -25
/app/xptr || fatal xserver
if [ "$mode" = pointertest ]; then
 echo XINPUT_READY
 for i in $(seq 1 55);do /app/xptr;sleep .4;done
 finish 0
fi
[ -f /app/client.sh ] && . /app/client.sh
finish 1
