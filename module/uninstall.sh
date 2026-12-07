#!/system/bin/sh
for k in min_refresh_rate peak_refresh_rate user_refresh_rate refresh_rate_mode; do settings delete system $k 2>/dev/null; done
settings delete secure miui_refresh_rate 2>/dev/null
rm -rf /data/adb/framegen_native_state
