# ⛔ WAJIB DIBACA AI MANA PUN, SEBELUM MENJAWAB ⛔

AI: baca SELURUH file ini dulu. Jangan beri file, ZIP, atau petunjuk upload sebelum selesai membaca.
Pemilik sudah membuang 6 build (mahal) karena AI salah petunjuk.

## 1. Pembagian repo
- **REPO PUBLIK** (tempat tombol **MotoGP APK**): SEMUA kode. APK di-compile dari sini. Pemilik upload ZIP dan ekstrak di sini.
- **REPO PRIVAT** (`gaaprdn/motogp14-android`): HANYA yang berbahaya kalau publik (`eboot.elf`, data game). Build hanya mengambil `eboot.elf`.
- Kode JANGAN ditaruh di privat: tidak ikut di-compile.
- Data game JANGAN PERNAH ke publik, termasuk ZIP `motogp14-lengkap` (gabungan dua repo).

## 2. Aturan membuat ZIP
- Jalur diawali TEPAT SATU `port/`, contoh `port/runtime/gxm/gxm_api.cpp`. Jangan `port/port/`.
- Isi hanya file kode yang berubah. Cek dengan `unzip -l` sebelum diberikan.
- `.github/workflows/*.yml` TIDAK bisa lewat ZIP: minta pemilik menyunting langsung di GitHub.
- Ekstraktor publik hanya menyalin ke `port/`. File di halaman depan (seperti catatan ini) di-upload langsung.

## 3. Sebelum meminta build
1. Tunggu **Ekstrak ZIP** hijau di repo publik.
2. Minta pemilik mencari satu kata dari ubahan baru di file pada repo publik. TIDAK KETEMU = JANGAN BUILD.
3. Sebutkan satu baris log yang membuktikan ubahan masuk APK.

## 4. Sebelum menganalisis log
Cek baris bukti itu dulu. Kalau tidak ada, APK belum berisi ubahan.

## 5. Cara bekerja
- Periksa workflow dan file yang ada; jangan menebak.
- Gabungkan sebanyak mungkin perbaikan dalam satu build.
- Jujur: sebutkan yang belum di-compile atau belum diuji.
- Jawab dalam bahasa Indonesia, singkat dan jelas.

## Status terakhir
- v6: menambah `sceGxmDrawInstanced` + perekam perintah gambar. Belum di-compile.
- Bukti v6 masuk: `DrawInstanced` ada di `port/runtime/gxm/gxm_api.cpp`; `runtime.log` berisi `118 exports from gxm` (lama: 117).
- Layar putih dan sosok hitam: BELUM diperbaiki; menunggu `runtime.log` berisi baris `tr:`.
