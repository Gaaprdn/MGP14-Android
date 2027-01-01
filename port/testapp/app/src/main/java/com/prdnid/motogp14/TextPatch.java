package com.prdnid.motogp14;

import java.io.*;
import java.nio.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

/** Menggabungkan semua teks menu ke COMMON_PLATFORM.ZTS di MENU.PSARC milik pemain.
 *  Hanya kode; tidak membawa data game. File asli disimpan sebagai MENU.PSARC.asli. */
final class TextPatch {
    private static final String COMMON = "COMMON_PLATFORM.ZTS";

    private static final class Item { String name; int field, off, size; }

    static String apply(File psarc) throws Exception {
        byte[] a = Files.readAllBytes(psarc.toPath());
        ByteBuffer h = ByteBuffer.wrap(a);                       // big-endian
        if (h.getInt(0) != 0x50534152 || h.getInt(16) != 30 || h.getInt(20) != 2)
            throw new IOException("format PSARC tidak dikenal");
        int tocLen = h.getInt(12), bsz = h.getInt(24), e1 = 32 + 30;
        int first = h.getInt(e1 + 16);
        int size = (int) u40(a, e1 + 20);
        long pos = u40(a, e1 + 25);
        byte[] mix = new byte[size];
        for (int b = first, done = 0; done < size; b++) {
            int c = h.getShort(92 + b * 2) & 0xffff;
            if (c == 0) c = bsz;
            int want = Math.min(bsz, size - done);
            if (c == want) System.arraycopy(a, (int) pos, mix, done, want);
            else {
                Inflater z = new Inflater();
                z.setInput(a, (int) pos, c);
                for (int got = 0; got < want; ) {
                    int n = z.inflate(mix, done + got, want - got);
                    if (n == 0) throw new IOException("blok rusak");
                    got += n;
                }
                z.end();
            }
            pos += c;
            done += want;
        }

        byte[] out = patchMix(mix);
        if (out == null) return "sudah lengkap";

        // Tulis ulang: manifes disalin apa adanya, MENU.MIX dikompres ulang
        long m0 = u40(a, 32 + 25), m1 = u40(a, e1 + 25);
        byte[] manifest = Arrays.copyOfRange(a, (int) m0, (int) m1);
        int blocks = (out.length + bsz - 1) / bsz;
        int newToc = 92 + (first + blocks) * 2;
        ByteBuffer toc = ByteBuffer.allocate(newToc);
        toc.put(a, 0, 92 + first * 2);
        toc.putInt(12, newToc);
        put40(toc.array(), 32 + 25, newToc);
        put40(toc.array(), e1 + 20, out.length);
        put40(toc.array(), e1 + 25, newToc + manifest.length);
        ByteArrayOutputStream data = new ByteArrayOutputStream(a.length);
        byte[] tmp = new byte[bsz];
        for (int i = 0; i < blocks; i++) {
            int at = i * bsz, want = Math.min(bsz, out.length - at);
            Deflater d = new Deflater(9);
            d.setInput(out, at, want);
            d.finish();
            int n = d.deflate(tmp, 0, want);
            boolean ok = d.finished() && n < want;
            d.end();
            if (ok) data.write(tmp, 0, n); else data.write(out, at, want);
            toc.putShort((short) (ok ? n : want == bsz ? 0 : want));
        }
        File part = new File(psarc.getPath() + ".baru"), keep = new File(psarc.getPath() + ".asli");
        try (FileOutputStream f = new FileOutputStream(part)) {
            f.write(toc.array());
            f.write(manifest);
            data.writeTo(f);
            f.getFD().sync();
        }
        if (!keep.exists()) Files.copy(psarc.toPath(), keep.toPath());
        Files.move(part.toPath(), psarc.toPath(), StandardCopyOption.REPLACE_EXISTING);
        return "ditambal";
    }

    /** null = tidak ada yang perlu diubah */
    static byte[] patchMix(byte[] mix) throws IOException {
        ByteBuffer m = ByteBuffer.wrap(mix).order(ByteOrder.LITTLE_ENDIAN);
        int count = m.getInt(4), o = m.getInt(8);
        List<Item> items = new ArrayList<>();
        for (int k = 0; k < count; k++) {
            int len = m.getInt(o);
            o += 4;
            byte[] n = new byte[len];
            for (int i = 0; i < len; i++) n[i] = (byte) (mix[o + i] ^ (i * 0x3A));
            o += len;
            Item it = new Item();
            it.name = new String(n, StandardCharsets.ISO_8859_1).replace("\0", "").toUpperCase(Locale.ROOT);
            it.field = o;
            it.off = m.getInt(o);
            it.size = m.getInt(o + 4);
            o += 22;
            items.add(it);
        }
        ByteArrayOutputStream extra = new ByteArrayOutputStream();
        int base = (mix.length + 31) & ~31, found = 0;
        byte[] dir = mix.clone();
        ByteBuffer d = ByteBuffer.wrap(dir).order(ByteOrder.LITTLE_ENDIAN);
        for (Item target : items) {
            if (!target.name.endsWith("\\" + COMMON)) continue;
            found++;
            String folder = target.name.substring(0, target.name.length() - COMMON.length());
            // urut hash tak bertanda; file belakangan menang
            TreeMap<Long, byte[]> all = new TreeMap<>();
            read(mix, target, all);
            for (Item it : items)
                if (it != target && it.name.startsWith(folder) && it.name.endsWith(".ZTS")
                        && it.name.indexOf('\\', folder.length()) < 0) read(mix, it, all);
            byte[] z = build(all);
            if (z.length == target.size
                    && Arrays.equals(z, Arrays.copyOfRange(mix, target.off, target.off + target.size))) continue;
            d.putInt(target.field, base + extra.size());
            d.putInt(target.field + 4, z.length);
            d.putInt(target.field + 8, z.length);
            extra.write(z);
            while (extra.size() % 32 != 0) extra.write(0);
        }
        if (found == 0) throw new IOException(COMMON + " tidak ditemukan");
        if (extra.size() == 0) return null;
        byte[] out = Arrays.copyOf(dir, base + extra.size());
        System.arraycopy(extra.toByteArray(), 0, out, base, extra.size());
        return out;
    }

    // Entri: u32 jumlahTeks, u32 hash, lalu tiap teks: u32 panjang, UTF-16
    private static void read(byte[] mix, Item it, Map<Long, byte[]> all) {
        ByteBuffer b = ByteBuffer.wrap(mix).order(ByteOrder.LITTLE_ENDIAN);
        int n = b.getInt(it.off + 4), o = it.off + 16;
        for (int k = 0; k < n; k++) {
            int start = o, c = b.getInt(o);
            long hash = b.getInt(o + 4) & 0xffffffffL;
            o += 8;
            boolean text = false;
            for (int i = 0; i < c; i++) {
                int len = b.getInt(o);
                if (len > 1) text = true;
                o += 4 + len * 2;
            }
            if (text) all.put(hash, Arrays.copyOfRange(mix, start, o));
        }
    }

    private static byte[] build(TreeMap<Long, byte[]> all) {
        int bytes = 16, need = 0, half = 0;
        for (byte[] e : all.values()) {
            ByteBuffer b = ByteBuffer.wrap(e).order(ByteOrder.LITTLE_ENDIAN);
            int c = b.getInt(0), o = 8;
            bytes += e.length;
            need += 16;
            half += c / 2;
            for (int i = 0; i < c; i++) {
                int len = b.getInt(o) * 2;
                need += 8 + ((len + 7) & ~7);
                o += 4 + len;
            }
        }
        int n = all.size();
        ByteBuffer z = ByteBuffer.allocate(Math.max(32, (bytes + 1) & ~1)).order(ByteOrder.LITTLE_ENDIAN);
        z.putInt(1).putInt(n).putInt(need).putInt(need - 8 * (half + n / 2));
        for (byte[] e : all.values()) z.put(e);
        return z.array();
    }

    private static long u40(byte[] a, int o) {
        long v = 0;
        for (int i = 0; i < 5; i++) v = v << 8 | (a[o + i] & 0xff);
        return v;
    }

    private static void put40(byte[] a, int o, long v) {
        for (int i = 4; i >= 0; i--, v >>>= 8) a[o + i] = (byte) v;
    }
}
