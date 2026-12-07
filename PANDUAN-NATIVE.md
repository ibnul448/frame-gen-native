# FrameGen Native (Zygisk) - Panduan

## Cara kerja
1. Zygisk memuat library kita ke proses game yang terdaftar di `games.conf` (config dibaca sebelum
   proses di-specialize; di luar daftar, library langsung dilepas = nol efek).
2. Thread kecil memasang hook GOT untuk `eglSwapBuffers` / `eglSwapBuffersWithDamageKHR` /
   `eglGetProcAddress` di semua library game (library game dimuat belakangan, jadi dipindai berkala).
3. Di tiap swap: salin back buffer (glBlitFramebuffer), hitung gerakan (predictive block matching,
   resolusi ME 1/4, 1/2, atau penuh sesuai profil), gambar frame interpolasi di t=k/N langsung ke back
   buffer, present dengan EGL_ANDROID_presentation_time, lalu frame asli. Tanpa capture layar,
   tanpa overlay, tanpa SurfaceFlinger tambahan, tanpa masalah sentuhan.
4. State GL game disimpan/dipulihkan di tiap frame (program, VAO, texture, sampler, FBO, viewport,
   blend/depth/stencil/scissor, mask).
5. Governor: bila game melambat >25% sejak aktif, beban diturunkan L1..L3 (L3 = lepas, passthrough).

## Build (tanpa PC)
1. Upload isi folder ini ke repo GitHub, jalankan workflow **Build FrameGen Native** (tab Actions).
2. Unduh artifact `FrameGen-Native-Module` -> ekstrak -> flash `FrameGen_Native_Zygisk.zip` di Magisk.
3. Magisk > Settings > Zygisk ON (KernelSU/APatch: pasang ZygiskNext). Reboot.
4. Tekan Action (ON), TUTUP PAKSA game, buka lagi. Statistik muncul di output Action berikutnya.

## Perintah
`su -c "framegen-native add com.nama.paket ringan"` | `mult 4` | `list` | `status`

## Batas
- Hanya arm64, hanya game OpenGL ES 3.x. Game Vulkan TIDAK didukung (perlu hook vkQueuePresentKHR).
- Pengali nyata = refresh layar / FPS game. Layar 120Hz: 2x -> game 60, 4x -> 30, 6x -> 20, 8x -> 15.
- Game yang membaca/menulis back buffer dengan cara khusus (MSAA default framebuffer, render langsung
  tanpa FBO) bisa menghasilkan gambar salah: hapus dari games.conf.
- RISIKO AKUN: inject library ke proses game online dapat terdeteksi anti-cheat (ACE, BattlEye, dll.)
  dan berujung BAN. Gunakan hanya di game offline / akun yang siap dikorbankan.
- Belum diuji di perangkat; kemungkinan perlu iterasi per game (log: `logcat -s FrameGenNative`).
