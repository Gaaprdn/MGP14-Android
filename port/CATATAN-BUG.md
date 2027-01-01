# Catatan percobaan perbaikan bug (MotoGP 14)

Tanda: ✅ berhasil · ❌ gagal · ⏳ belum diuji / belum terbukti

## Bug 1: teks label menu kosong
Gejala: nama, angka, dan umur tampil; label terjemahan kosong.

| No | Percobaan / dugaan | Hasil | Keterangan |
|----|--------------------|-------|------------|
| 1 | Isi konstanta `_FInf` / `_FNan` | ❌ | Log berisi `_FInf=7f800000`, teks tetap kosong |
| 2 | Ganti Game language di launcher | ❌ | Sudah dicoba pemilik, hasil sama |
| 3 | Periksa `DATA.PSARC` | ❌ | Tabel teks menu belum ketemu; hanya ada konfigurasi bahasa |
| 4 | Periksa `MEDIA.PSARC` | ❌ | 40 file (suara/reverb, shader, action map); tidak ada tabel teks |
| 5 | Periksa `MENU3D.PSARC` | ❌ | 12 file (tampilan 3D menu); tidak ada tabel teks |
| 6 | Urai semua `.MIX` di `BOX`, `DATA`, `MENU` | ✅ | Tabel teks ada di `MENU.PSARC` → `MENU.MIX` → `MENU/TEXT/*.ZTS` (UTF-16) |
| 7 | Dugaan konfigurasi US membuat teks kosong (`szDir` kosong) | ❌ | `MENU/TEXT/` (tanpa folder bahasa) juga berisi teks; kelima folder bahasa lengkap |
| 8 | `gr_env.txt` berisi `GR_LANG=18` (Inggris UK) di `PrdnID/MotoGP14/` | ❌ | Log berisi `Vita system language: 18`, pemilik: tidak ngaruh |
| 9 | Probe `TXT` di fungsi `CML_ZTextDictionary` (diagnostik, bukan perbaikan) | ⏳ | Belum di-compile. Bukti masuk: baris `TXT fn=` di `runtime.log` |

Temuan dari DATA.PSARC: ada dua konfigurasi bahasa. Satu untuk ukenglish, german, french, spanish, italian.
Satu lagi (US) nama foldernya kosong (`szDir`). Belum diketahui mana yang dipakai game.

Temuan 30 Des 2026 (dari runtime.log dan kode, bukan perbaikan):
- Suara narator dibuka dari folder `UKENGLISH`.
- Semua fungsi SceLibc yang diimpor game sudah ada di runtime (belum tentu semuanya benar).
- Tidak ada panggilan font sistem (ScePvf) yang terlihat di log.

Cara membaca `.MIX` (30 Des 2026): header 4×u32 (1, jumlah file, posisi daftar, 1). Tiap entri: u32 panjang nama,
nama di-XOR dengan `(i*0x3A)&0xFF`, u32 posisi, u32 ukuran, u32 ukuran, 10 byte lain.
`eboot.elf` memuat teks lewat `CML_ZTextDictionary` (`/LIBS/TEXT`).
Penyebab teks kosong BELUM ketemu. Fungsi `wcs*` di `libc.c` sudah memakai 16-bit dan tidak terlihat salah
untuk huruf biasa (dibaca saja, belum diuji). Berikutnya: periksa `runtime.log`.

Temuan 30 Des 2026 (kode): percobaan no. 2 kemungkinan tidak pernah berlaku. APK uji (`port/testapp`) tidak punya
pilihan bahasa, dan log menunjukkan `Vita system language: 1`. Game membaca `gr_env.txt` dari `PrdnID/MotoGP14/`.

Temuan 2 Jan 2027: di screenshot, label panel kanan (Name, Surname, Nickname, Abbreviation, Age, Riding Style)
sudah tampil. Perbaikan mana yang membuatnya tampil belum dipastikan. Dua kunci masih kosong:
`dc99c2bd9894aaf4` dan `33ff64f132c2b49d` (belum tentu bug).

## Bug 2: layar putih dan sosok hitam
| No | Percobaan | Hasil | Keterangan |
|----|-----------|-------|------------|
| 1 | v6: `sceGxmDrawInstanced` + perekam perintah gambar | ⏳ | Menurut catatan lama belum memperbaiki; menunggu log berisi `tr:` |
| 2 | Baca `runtime.log` baris `tr:` | ⏳ | Terekam di detik 33,00-33,09, sebelum layar pembalap dimuat (34,5-35,1). Di screenshot terbaru pembalap bertekstur; layar putih/sosok hitam belum dipastikan ulang |

## Bug 3: daftar panel kiri Rider Customization kosong
Gejala: panel kiri kosong, layar tidak pindah. Game tidak hang. Tombol Start dan X dari gamepad tercatat di log.

| No | Percobaan / dugaan | Hasil | Keterangan |
|----|--------------------|-------|------------|
| 1 | `GXM_TRACE=1`: gambar dilewati karena shader hilang | ❌ | Sekitar 209 ribu baris draw, tidak ada `SKIP missing module` |
| 2 | Sentuh dan geser area kiri | ❌ | Tidak ada reaksi |
| 3 | Gamepad | ❌ | Tetap kosong, tidak pindah |
| 4 | Lewati layar dengan save data | ❌ | Pemilik tidak punya save |
| 5 | Saklar v7 (`GXM_NO_*`) di `gr_env.txt` | ⏳ | Belum di-compile |
| 6 | Log v7 `GR_LIST_LOG=1` (baris `list:`) | ⏳ | Belum di-compile; hanya mencatat permintaan teks |

Catatan: `PCSB00316` adalah kode MotoGP 13; di port ini dipakai sebagai nama folder. Jangan diganti.
