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

## Status terakhir (2 Januari 2027, sekitar build ke-40)
Masalah: daftar di panel kiri Rider Customization kosong. Tombol gamepad sampai ke game (Start, X tercatat), layar tidak pindah. Game tidak hang.

Sudah diperiksa:
- GXM_TRACE=1: tidak ada `SKIP missing module`.
- Judul dan data pembalap tampil; teks pilihan daftar kiri tidak terlihat diminta di log P3.
- Kunci teks dc99c2bd9894aaf4 dan 33ff64f132c2b49d menghasilkan teks kosong (belum tentu bug).
- Stencil: kode terlihat wajar, belum diuji di perangkat.
- PCSB00316 sebenarnya kode MotoGP 13; di port ini hanya nama folder (data yang jalan MotoGP 14). Jangan ganti.

Build v7 (BELUM di-compile): `motogp14-v7-saklar.zip`.
- gr_env.txt, satu per kali: GXM_NO_STENCIL, GXM_NO_SCISSOR, GXM_NO_DEPTH, GXM_NO_COMPOSEFIX, GXM_NO_BLEND, GXM_NO_CULL, GXM_NO_NANFIX (=1).
- GR_LIST_LOG=1: baris `list:` di runtime.log.
- Bukti masuk: `GR_LIST_LOG` ada di port/runtime/core/rt_log.c; log berisi `diag v7:`.
