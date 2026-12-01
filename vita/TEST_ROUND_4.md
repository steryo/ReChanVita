# ReChanVita test turu 4 (2026-11-28)

VPK: `ReChanVita.vpk`. Üstüne kur, silmeye gerek yok. Dosya oluşturmak yok.

Bu build'de yeni: **doku önbelleği** artık varsayılan. Hub'ın 14 FPS yerine
60'a yakın çalışması bekleniyor. Start menüsü düzeltmesi de içinde.

## Test görünümü tuşu: L + R basılıyken Select

Her basış sıradakine geçer:

1. **cache**: yeni yol (açılışta bu)
2. **normal**: eski yol (14 FPS olan)
3. **notex**: dokusuz
4. **dbg_bpp**: kırmızı / yeşil tonlu
5. **dbg_keyed**: macenta
6. tekrar **cache**

## Adımlar (yaklaşık 10 dakika)

1. **Hub FPS:** Hub'da sabit bir yerde 15 saniye dur, FPS'i yaz (cache).
   L+R+Select bir kez: **normal**. 15 saniye bekle, FPS'i yaz.
   L+R+Select dört kez daha: tekrar **cache**.
2. **Görüntü:** cache görünümünde hub'ın ve Jackie'nin ekran görüntüsünü al.
   Normal görünümle farklı görünen her şeyi yaz: yanlış renk, eksik doku,
   titreyen yüzey, kolda desen.
3. **Start:** Hub'da Start'a bas, menü açılmalı. Kapat. Bunu 5 kez tekrarla.
   Her seferinde açıldı mı yaz.
4. **Bölüm:** Bir bölüme gir, 30 saniye oyna (cache). FPS'i ve garip görünen
   her şeyi yaz.

## Gönderilecekler

`ux0:data/rechan/` içinden:

1. `pddi_vita.log`
2. `rechan.log`
3. Ekran görüntüleri
4. Not ettiğin FPS'ler ve Start sonuçları
5. Çökme olursa `ux0:data/` içindeki en yeni `psp2core-*` dosyası
