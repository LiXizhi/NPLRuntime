case "$mode" in
initdrive|install)
 cd /mnt/release
 zip='paracraft-530_0.5.30~n1.6.kylin10_arm64.zip'
 src='https://cdn.keepwork.com/keepwork/cdn/paracraft/kylin-v10/arm64/0.5.30-n1.6-0f34412d/'
 download() {
   curl -4 -fSs --retry 3 --max-time 600 --connect-timeout 20 -w 'CDN status=%{http_code} size=%{size_download} duration=%{time_total}\n' "$src$1" -o "$1.tmp" && mv "$1.tmp" "$1"
 }
 download "$zip.sha256" || fatal https
 printf '%s  %s\n' '0f34412d7ba4023210d71ac4168cf7101ad5fa4109f848f7372515d496d37985' "$zip" >/tmp/release.sha256
 if [ ! -f "$zip" ] || ! sha256sum -c /tmp/release.sha256 2>/dev/null;then
   echo DOWNLOADING_ZIP
   download "$zip" || fatal download
 fi
 sha256sum -c /tmp/release.sha256 && cmp /tmp/release.sha256 "$zip.sha256" || fatal checksum
 echo CDN_ZIP_VERIFIED
 python3 -I - "$zip" <<'PY' || fatal unzip
import sys,zipfile,shutil
with zipfile.ZipFile(sys.argv[1]) as z:
 for f in ['paracraft-530_0.5.30~n1.6.kylin10_arm64.deb', 'paracraft-530-resources_530.1_all.deb']:
  for filename in [f,f+'.sha256']:
   with z.open('kylin-v10-530/'+filename) as src,open(filename,'wb') as out:
    shutil.copyfileobj(src,out,1048576)
PY
 sha256sum -c ./paracraft-530_0.5.30~n1.6.kylin10_arm64.deb.sha256 && sha256sum -c ./paracraft-530-resources_530.1_all.deb.sha256 || fatal deb
 echo APT_INSTALL_START;date
 /usr/bin/apt-get -y --no-install-recommends install ./paracraft-530-resources_530.1_all.deb ./paracraft-530_0.5.30~n1.6.kylin10_arm64.deb || fatal apt_install
 /usr/bin/dpkg --audit || fatal audit
 /usr/bin/paracraft-530 --version || fatal client
 echo APT_INSTALL_DONE;date
 sync
 finish 0;;
*) . /app/update.sh; . /app/next.sh;;
esac
