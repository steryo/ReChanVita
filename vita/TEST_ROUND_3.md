# ReChanVita test turu 3 (2026-11-28)

VPK: `ReChanVita.vpk`, sha256 `01bbede8…`. Üstüne kurman yeterli, silmeye gerek yok.

**Bu turda hiçbir dosya oluşturman gerekmiyor.** 2. turdaki `perf_novram`,
`dbg_bpp`, `dbg_keyed` dosyaları oyun tarafından hiç bulunamadı (log'da tek
satır yok). `ux0:data/rechan/` içinde duruyorlarsa silebilirsin, artık
kullanılmıyorlar.

Test bitince `ux0:data/rechan/` içinden şunları gönder:

- `pddi_vita.log`
- `rechan.log` (artık her açılışta silinmiyor, tüm açılışları içeriyor)
- Çökme olduysa `ux0:data/` altındaki en yeni `psp2core-*` dosyası

## Test görünümü tuşu: L + R basılıyken Select

L ve R'yi basılı tut, Select'e bas. Her basış sıradaki görünüme geçer:

1. **normal**: oyunun kendisi
2. **notex**: modeller dokusuz, düz renk
3. **dbg_bpp**: modeller kırmızı / yeşil / mavi tonlu
4. **dbg_keyed**: normal görüntü, ama kesilen pikseller düz macenta
5. tekrar **normal**

Görüntü her basışta gözle görülür şekilde değişmeli. Değişmiyorsa bunu yaz.
Select oyunda durum ekranını da açabilir, bu normal.

## 1. Açılış ve başlık ekranı
1. Oyunu aç, başlık ekranına ("press any button") kadar bekle. Oyunu kapat.
2. Tekrar aç. Bu sefer açılış ve başlık ekranı belirgin şekilde daha hızlı
   gelmeli (shader'lar kayıttan yükleniyor). Başlık ekranındaki FPS'i yaz.

## 2. Hub FPS A/B
1. Hub'da sabit bir yerde dur, 15 saniye bekle (görünüm: normal).
2. L+R+Select: **notex**. Aynı yerde 15 saniye bekle.
3. Her ikisinde sol üstteki FPS'i yaz.

## 3. Kol
Görünüm hâlâ notex ise:
1. L+R+Select: **dbg_bpp**. Jackie'nin kolunun yakından ekran görüntüsünü al.
2. L+R+Select: **dbg_keyed**. Kolun yine ekran görüntüsünü al.
3. L+R+Select: **normal**'e dön.

## 4. Start / Select
1. Hub'da Start'a bas: menü açılmalı. Kapat.
2. Tekrar Start'a ve (L/R basmadan) Select'e bas, birkaç kez.
3. Ne yaptığını ve ne olduğunu sırayla not al (ör. "Start → menü açıldı;
   kapattım; Start → hiçbir şey").

## 5. Video
Menüden New Game ile giriş videosunu izle. Takılıyor mu, yaz. New Game
mevcut kaydın üzerine yazabilir; kaydını kaybetmek istemiyorsan bu adımı
en sona bırak ya da atla.
