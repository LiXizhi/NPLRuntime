# The engine appends to log.txt across launches. Ignore earlier sessions,
# including the last successful frame sample before an upgrade.
log="$profile/log.txt"
offset=$(stat -c %s "$log" 2>/dev/null || echo 0)
current_log() {
 size=$(stat -c %s "$log" 2>/dev/null || echo 0)
 if [ "$size" -lt "$offset" ];then offset=0;fi
 tail -c "+$((offset + 1))" "$log" 2>/dev/null
}
/usr/bin/python3 /app/player.py linuxframestats=true >/tmp/client.out 2>&1 &
game=$!
/usr/bin/python3 -I /app/keyboard.py "$game" &
keyboard=$!
echo "CLIENT_PID=$game"
(
 start=$(date +%s)
 while kill -0 "$game" 2>/dev/null;do
  if /app/focus|grep -q 'Paracraft.*focused=1' && current_log | grep -q 'WorldCommon.OpenWorld' &&
     current_log | grep -q '^LinuxFrameStats';then
   /app/focus
   /app/xptr
   echo IN_WORLD
   if [ "$mode" != play ];then
    sleep 6
    /app/xptr
    /usr/bin/python3 -I /app/mouse.py || echo FOCUS_FAILED
    echo DRAG_READY
    sleep 9
    /app/xptr
    echo DRAG_END
    if [ "$mode" = recheck ];then
      /usr/sbin/paracraft-530-update | grep 'deferred' && echo DEFER_OK || echo NO_DEFER
    fi
   fi
   current_log | grep -E 'WorldCommon.OpenWorld|LinuxRenderProfile|LinuxFrameStats' |tail -5
   /app/xptr
   echo CLIENT_READY
   sync
   if [ "$mode" != play ];then sleep 4;kill -TERM "$game";fi
   break
  fi
  if [ $(( $(date +%s) - start )) -gt 520 ];then
   echo LOAD_TIMEOUT
   if [ "$mode" != play ];then kill -TERM "$game";fi
   break
  fi
  sleep 2
 done
) &
watcher=$!
wait "$game";rc=$?
kill "$watcher" 2>/dev/null
kill "$keyboard" 2>/dev/null
echo "CLIENT_EXIT=$rc"
if [ "$rc" != 0 ];then tail -10 /tmp/client.out;tail -6 "$profile/log.txt" |cut -c1-160;fatal game;fi
cd /app
if [ "$mode" = first ];then
 /usr/bin/python3 -I /app/preserve.py seed || fatal seed
elif [ "$mode" = recheck ];then
 check_files
fi
sync
finish 0
