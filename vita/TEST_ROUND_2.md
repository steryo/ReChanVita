# ReChanVita test turu 2 (2026-11-28)

VPK: `ReChanVita.vpk`, sha256 `d7b4dbe0…`. Kurmadan önce eski sürümü silmeye gerek yok.

Her adımdan sonra konsolu kapatmadan bir sonrakine geçebilirsin. Test bitince
`ux0:data/rechan/` içinden şunları gönder:

- `pddi_vita.log`
- `rechan.log`
- Çökme olduysa `ux0:data/` altındaki en yeni `psp2core-*` dosyası

## Hazırlık
`ux0:data/rechan/` içinde `perf_novram`, `dbg_bpp`, `dbg_keyed` dosyalarından
hiçbiri olmasın.

## 1. Açılış, başlık ekranı, video (dosya yok)
1. Oyunu aç. **İlk açılış** shader'ları derleyip `ux0:data/rechan/shadercache/`
   içine kaydeder, bu açılış yine yavaş olabilir.
2. Oyunu kapatıp **tekrar aç**. Başlık ekranı ("press any button") artık akıcı
   olmalı. Ne kadar akıcı olduğunu yaz (sol üstteki FPS sayacı).
3. New Game ile giriş videosunu izle. Takılıyor mu? Video artık daha bloklu
   (PSX'teki gibi) görünecek, bu bilerek yapıldı.

## 2. Start / Select
1. Hub'da Start'a bas: menü açılmalı. Kapat.
2. Tekrar Start ve Select'e bas. Çalışmıyorsa birkaç kez daha bas.
3. Bir bölüme girip çıkınca tekrar dene.

Her basış log'a `[input] … pressed` satırı yazıyor. Ne yaptığını ve ne
olduğunu sırasıyla not al (ör. "hub'da Start → menü açıldı; kapattım;
Start → hiçbir şey").

## 3. Hub FPS A/B testi
1. Hub'da 20 saniye dolaş, FPS'i yaz.
2. Oyunu kapat, `ux0:data/rechan/perf_novram` adında **boş bir dosya** oluştur.
3. Oyunu aç, hub'da aynı yerde 20 saniye dolaş. Modeller **dokusuz** (düz renk)
   görünecek. FPS'i yaz.
4. Oyunu kapat, `perf_novram` dosyasını **sil**.

## 4. Kol hatası: teşhis görünümleri
1. `ux0:data/rechan/dbg_bpp` adında boş bir dosya oluştur, oyunu aç, hub'da
   Jackie'nin kollarının yakından ekran görüntüsünü al. Her şey kırmızı / yeşil
   / mavi tonlu görünecek.
2. Oyunu kapat, `dbg_bpp`'yi sil, `dbg_keyed` oluştur, oyunu aç, yine kolun
   ekran görüntüsünü al. Bazı pikseller düz macenta olabilir.
3. Oyunu kapat, `dbg_keyed`'i sil.

## 5. Bölüm
Bir bölüme gir, 30 saniye oyna. FPS'i ve gözüne çarpan her şeyi yaz.

---

Bu turda ölçülenler (log'larda):

- `[perf]` her saniye FPS, CPU ve GPU (swap) süresi, draw sayısı
- `[MoviePlayer][CPU-bound] per video frame` video karesi başına çözme, okuma
  ve yükleme süresi
- `[gpu] program … loaded from cache` shader önbelleği çalışıyor mu
- `[gpu] VRAM dirty rect` VRAM'in hangi bölgeleri oyun sırasında değişiyor
- `[input] … pressed` Start / Select basışlarında oyunun durumu
