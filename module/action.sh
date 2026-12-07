#!/system/bin/sh
MODDIR=${0%/*}
CFG=$MODDIR/config.txt
STATE=/data/adb/framegen_native_state
mkdir -p $STATE

max_hz() {
  hz=$(dumpsys display 2>/dev/null | grep -o 'fps=[0-9.]*' | cut -d= -f2 | cut -d. -f1 | sort -n | tail -1)
  [ -z "$hz" ] && hz=60
  echo $hz
}
set_refresh() {
  settings put system min_refresh_rate $1; settings put system peak_refresh_rate $1
  settings put system user_refresh_rate $1; settings put system refresh_rate_mode 2
  settings put secure miui_refresh_rate $1
}
reset_refresh() {
  for k in min_refresh_rate peak_refresh_rate user_refresh_rate refresh_rate_mode; do settings delete system $k 2>/dev/null; done
  settings delete secure miui_refresh_rate 2>/dev/null
}
setkv() { grep -q "^$1=" $CFG && sed -i "s/^$1=.*/$1=$2/" $CFG || echo "$1=$2" >> $CFG; }

echo "================================="
echo "  FrameGen Native v1.0"
echo "================================="
z=$(magisk --sqlite "SELECT value FROM settings WHERE key='zygisk'" 2>/dev/null)
[ -n "$z" ] && echo "- Zygisk Magisk: ${z#value=} (harus 1)"

if grep -q '^enabled=1' $CFG; then
  setkv enabled 0
  reset_refresh
  echo "- STATUS: OFF. Restart game untuk melepas hook."
else
  HZ=$(max_hz)
  setkv enabled 1
  setkv refresh $HZ
  set_refresh $HZ
  echo "- STATUS: ON | layar ${HZ}Hz dikunci | pengali maks $(grep '^mult=' $CFG | cut -d= -f2)x"
  echo "- RESTART game (tutup paksa lalu buka) agar hook aktif."
  echo "- Batas FPS game = $((HZ / $(grep '^mult=' $CFG | cut -d= -f2))) untuk pengali penuh."
fi
echo "---------------------------------"
echo "Game terdaftar:"; grep -v '^#' $MODDIR/games.conf
for d in /data/data/*/cache/fg_stats.txt; do
  [ -f "$d" ] && echo "[$(echo $d | cut -d/ -f4)] $(cat $d)"
done
