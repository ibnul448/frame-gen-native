SKIPUNZIP=0
ui_print "================================="
ui_print "  FrameGen Native v1.0 (Zygisk)"
ui_print "================================="
[ "$ARCH" = "arm64" ] || abort "! Hanya arm64 yang didukung"
[ -f "$MODPATH/zygisk/arm64-v8a.so" ] || abort "! zygisk/arm64-v8a.so tidak ada (build dulu lewat GitHub Actions)"
if [ -f /data/adb/modules/framegen_native/config.txt ]; then
  cp /data/adb/modules/framegen_native/config.txt $MODPATH/config.txt
  cp /data/adb/modules/framegen_native/games.conf $MODPATH/games.conf
else
cat > $MODPATH/config.txt <<'C'
# enabled: diatur oleh tombol Action
enabled=0
# pengali maks 2..8 (nyata = refresh layar / FPS game)
mult=2
# refresh layar (Hz), ditulis otomatis oleh Action
refresh=120
C
cat > $MODPATH/games.conf <<'G'
# paket=profil  (ringan | seimbang | kualitas)
# ringan: ME 1/4 res, pengali maks 2 | seimbang: ME 1/2 res | kualitas: ME resolusi penuh
com.miHoYo.GenshinImpact=ringan
com.HoYoverse.hkrpgoversea=ringan
com.mobile.legends=seimbang
com.dts.freefireth=seimbang
com.dts.freefiremax=seimbang
com.activision.callofduty.shooter=seimbang
com.tencent.ig=kualitas
G
fi
set_perm_recursive $MODPATH 0 0 0755 0644
set_perm $MODPATH/action.sh 0 0 0755
set_perm $MODPATH/uninstall.sh 0 0 0755
set_perm $MODPATH/system/bin/framegen-native 0 0 0755
ui_print "- Wajib: Magisk > Settings > Zygisk ON (KernelSU: ZygiskNext)"
ui_print "- Reboot, lalu tekan Action (ON), lalu RESTART game"
ui_print "- PERINGATAN: inject ke proses game dapat memicu anti-cheat/ban"
