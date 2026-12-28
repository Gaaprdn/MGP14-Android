# ROADMAP: Port MotoGP 14 (PCSB00316, EUR) ke Android
Basis: `gravity-rush-recomp`. Diperbarui setiap satu tahap/perbaikan selesai.
Status: ⬜ belum · 🟡 sedang · ✅ selesai

## Hasil analisis awal (analisis statis)

| Hal | MotoGP 14 | Catatan |
|---|---|---|
| EBOOT | ELF ARM, sudah terdekripsi | Bisa langsung dianalisis |
| Tipe | `0xFE04` (relocatable) | Basis mengharapkan `0xFE00`; loader hanya memberi peringatan |
| Segmen kode | sekitar 23,5 MB di `0x81000000` | |
| Segmen data | `0x82670000`–`0x827EEF14` | Sempat bentrok dengan `GMAP_USER_BASE`; sudah diperbaiki |
| Fungsi (tabel exidx) | 106.513 | Gravity Rush: 21.114 |
| Import | 635 dari 42 library | Kira-kira 320 sudah dirujuk runtime (perkiraan kasar dari pencarian teks) |
| Penanda shader `GXP` di EBOOT | 46 | Mungkin ada shader lain di data game |

## ⬜ Tahap 0: Persiapan
- Repo GitHub **privat**. EBOOT, lisensi, data game, dan kode hasil translasi jangan pernah dipublikasikan.
- Siapkan data game terdekripsi dari `.pkg` + lisensi (`work.bin`/`.rif`).
- Build lewat GitHub Actions, karena kamu hanya pakai HP.
- **Selesai jika:** data game bisa dibuka dan daftar file-nya tercatat.

## 🟡 Tahap 1: Rekompilasi kode
- ✅ Peta memori diperbaiki: `GMAP_USER_BASE` pindah ke `0x83000000` (lolos cek sintaks di host).
- ✅ Pencarian fungsi berhasil di GitHub Actions: 107.437 fungsi.
- ✅ Translasi ke C selesai: 107.437 fungsi, 7,59 juta instruksi (6 tidak didukung, 9 gagal decode, 2 lompatan tidak terpecahkan).
- ✅ Semua file C lolos compile ARM64 (hanya peringatan).
- 🟡 Link `libgravityport.so` lewat `motogp-link.yml`; menunggu run.
- Periksa relokasi dan variabel import untuk `0xFE04`; perbarui komentar/alamat khusus di `loader.c`.
- Hapus ketergantungan pada Gravity Rush: `meta/`, patch 60 fps/widescreen, SHA-256 EBOOT, alamat di `fios.c`.
- Jalankan `recomp/main.py`, lalu catat instruksi yang tidak didukung dan lompatan yang tidak terpecahkan.
- Pecah hasil C dan batasi paralelisme agar RAM runner cukup.
- **Selesai jika:** `.so` ARM64 berhasil ter-compile dan ter-link.

## ⬜ Tahap 2: Boot sampai game loop
- Lengkapi `SceLibc`, `SceLibm`, `SceLibstdcxx` (0 dari 24 terdeteksi).
- Lengkapi kernel, thread, dan `SceFios2`.
- Stub "offline" untuk semua `SceNp*`, `SceNet`, `SceVoice`.
- **Selesai jika:** log menunjukkan `module_start` berjalan dan frame pertama diminta.

## ⬜ Tahap 3: Grafis
- Lengkapi fungsi `SceGxm` yang belum ada.
- Terjemahkan shader game ke SPIR-V, perbaiki yang gagal.
- Sesuaikan render target dan hilangkan hack khusus Gravity Rush.
- **Selesai jika:** menu utama tampil dengan benar.

## ⬜ Tahap 4: Audio dan video
- `SceNgs` (0 dari 35 terdeteksi): mesin suara, musik, dan mesin motor. Ini pekerjaan besar.
- `SceAvPlayer` (0 dari 16): video intro. Sementara bisa dilewati.
- **Selesai jika:** musik dan efek suara terdengar di menu.

## ⬜ Tahap 5: Balapan bisa dimainkan
- Kontrol gamepad dan sentuh (gas, rem, miring).
- Simpan data (`SceAppUtil`, dialog sistem).
- Perbaiki crash, fisika, dan loading lintasan.
- **Selesai jika:** satu balapan penuh tamat dan progres tersimpan.

## ⬜ Tahap 6: Aplikasi dan optimasi
- Ganti ID paket, nama, ikon, dan pemeriksaan file di launcher ke PCSB00316.
- Ukur FPS dan suhu; baru setelah itu pertimbangkan resolusi tinggi, widescreen, dan 60 fps.
- **Selesai jika:** stabil di HP kamu pada target asli game.

## Risiko utama
1. **Ukuran kode:** sekitar 5 kali Gravity Rush menurut jumlah fungsi. Build di HP kemungkinan berat atau gagal karena RAM.
2. **Kapasitas runner:** puncak RAM run pertama hanya sekitar 0,3 GB sampai berhenti; rekompilasi dan compile sudah berhasil di runner.
3. **Audio NGS:** belum terlihat ada di basis.
4. **GPU:** basis paling banyak diuji di Adreno; Mali bisa bermasalah.
