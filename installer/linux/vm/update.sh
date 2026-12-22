export PATH=/usr/sbin:/usr/bin:/sbin:/bin
echo "ACCOUNT $(id -u) ARCH $(/usr/bin/dpkg --print-architecture)"
/usr/bin/dpkg --audit paracraft-530 paracraft-530-resources || fatal dpkg_audit
/usr/bin/dpkg-query -W -f='${Package} ${Status} ${Version}\n' paracraft-530 paracraft-530-resources || fatal not_installed
/usr/bin/paracraft-530 --version || fatal launch_file_missing
check_files() {
  /usr/bin/python3 -I /app/preserve.py check || fatal preservation
}
channel=/etc/paracraft-530/updates
provision_snapshot() {
  # Only this VM's local channel can be provisioned from its trusted
  # initramfs. A public repository cannot replace its own trust root.
  [ -f /app/channel.gpg ] && [ -f /app/snapshot.sha256 ] || return 0
  [ "$(cat "$channel/source")" = 'file:/app/repo' ] || return 0
  [ ! -L "$channel" ] && [ ! -L "$channel/channel.gpg" ] || fatal invalid_channel
  old=6a4e8ed9a8db411bae8ee22de26558a50569e9efe09ca64541d846a126ce8de4
  if ! cmp -s /app/channel.gpg "$channel/channel.gpg";then
    [ "$(sha256sum "$channel/channel.gpg" | cut -d' ' -f1)" = "$old" ] || return 0
    rotate=yes
  fi
  # Authenticate the replacement before persisting it. An invalid image
  # leaves the installed client and its current keyring untouched.
  [ "$(sha256sum /app/repo/InRelease | cut -d' ' -f1)" = "$(cat /app/snapshot.sha256)" ] &&
    /usr/bin/gpgv --keyring /app/channel.gpg /app/repo/InRelease || {
      echo INVALID_LOCAL_SNAPSHOT
      return 1
    }
  for f in channel.gpg snapshot.sha256; do
    if ! cmp -s "/app/$f" "$channel/$f"; then
      tmp=$(mktemp "$channel/.provision.XXXXXX") || return 1
      cp "/app/$f" "$tmp" && chmod 644 "$tmp" && mv -f "$tmp" "$channel/$f" || return 1
    fi
  done
  if [ "$rotate" = yes ];then echo QA_KEY_ROTATED;fi
  snapshot_ready=yes
  echo QA_SNAPSHOT_VERIFIED
}
if [ "$mode" = first ];then
 /usr/bin/dpkg --verify paracraft-530-resources || fatal invalid_resources
 echo CHECK_RESOURCES_OK
 /usr/bin/dpkg --verify paracraft-530 || fatal invalid_client
 echo CHECK_BASE_OK
fi
if [ "$mode" = setupdates ];then
  check_files
  mkdir -p /etc/paracraft-530/updates
  cp /app/channel.gpg /etc/paracraft-530/updates/channel.gpg || fatal missing_key
  echo 'file:/app/repo/corrupt' >/etc/paracraft-530/updates/source
  chmod 644 /etc/paracraft-530/updates/*
  if /usr/bin/python3 -I /app/updater.py; then fatal unexpected_acceptance; fi
  echo TAMPER_REJECTED
  /usr/bin/paracraft-530 --version |grep -F 'n1.6.kylin10' || fatal unexpected_change
  echo 'file:/app/repo' >/etc/paracraft-530/updates/source
  check_files
  sync
  echo QA_CHANNEL_CONFIGURED
  finish 0
fi
if [ "$mode" = upgrade ] || [ "$mode" = recheck ] || [ "$mode" = play ];then
  if [ "$mode" != play ];then check_files;fi
  if [ -f "$channel/source" ] && provision_snapshot;then
   echo "AUTO_CHECK_BEGIN $(date -u)"
   update=/usr/sbin/paracraft-530-update
   [ -x "$update" ] || update=/app/updater.py
   # n1.7 has no snapshot support. A VM first booted more than a week
   # after signing can bootstrap with the trusted image's updater.
   if [ "$snapshot_ready" = yes ] && ! grep -q 'snapshot.sha256' "$update";then
     update=/app/updater.py
     echo QA_SNAPSHOT_BOOTSTRAP
   fi
   if /usr/bin/python3 -I "$update" >/tmp/update.log 2>&1;then
    tail -16 /tmp/update.log
    echo AUTO_CHECK_OK
   else
    tail -22 /tmp/update.log
    if [ "$mode" = play ];then echo AUTO_CHECK_FAILED;else fatal auto_update;fi
   fi
   sync
   /usr/bin/paracraft-530 --version
  fi
  if [ "$mode" != play ];then
   /usr/bin/paracraft-530 --version|grep -F 'n1.8.kylin10' || fatal not_upgraded
   check_files
   if [ "$mode" = upgrade ];then
     /usr/bin/dpkg --audit paracraft-530 paracraft-530-resources || fatal dpkg_audit
     /usr/bin/dpkg --verify paracraft-530 >/tmp/check || fatal checksum
     if [ -s /tmp/check ];then head -4 /tmp/check;fatal changed_files;fi
     echo AUTO_UPGRADE_INSTALLED
     finish 0
   fi
  fi
fi
