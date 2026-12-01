# ReChanVita test turu 6 (2026-11-28)

VPK: `ReChanVita.vpk`. Üstüne kur, silmeye gerek yok. Dosya oluşturmak yok.

Bu turda düzeltme yok, yalnızca ölçüm ve kayıt var:
- **Gürültü:** L+R+Select'e her basışta oyun VRAM'in kopyasını `ux0:data/rechan/`
  içine yazıyor. Jackie'nin dokusunu bilgisayarda bu kopyadan çözeceğim.
- **Bölüm FPS'i:** Log artık çizim süresini parçalarına ayırıyor: dünya blokları,
  karakterler, GPU'ya gönderim.

## Adımlar (yaklaşık 10 dakika)

1. **Hub, Jackie yakın planda:** Kamerayı Jackie'ye yaklaştır; kolu ve saçı
   ekranda büyük görünsün. PS tuşuyla bir ekran görüntüsü al.
2. **Kayıt:** Jackie hareket etmeden L+R basılıyken Select'e **5 kez** bas. Her
   basış arasında 2 saniye bekle. Görünüm 5 basışta dönüp tekrar normal
   görünüme (cache) gelir. Her basış kaydı yeniler; son kayıt normal görünümde alınır.
   Basarken Jackie yuvarlanabilir ya da savunmaya geçebilir, sorun değil.
3. **Bölüm:** FPS'in düştüğü bölüme gir. Önce ışıklı bir bölgenin dışında 20
   saniye, sonra FPS'in düştüğü ışıklı bölgede 20 saniye dur. İkisinde de
   FPS'i yaz. Düşüşün olduğu yerin ekran görüntüsünü al.

## Gönderilecekler

`ux0:data/rechan/` içinden:

1. `pddi_vita.log`
2. `rechan.log`
3. `vram_dump.bin`, `vram_dump.bin.atlas`, `vram_dump.bin.entries.txt`,
   `vram_dump.bin.screen` (dördü de)
4. Ekran görüntüleri
5. Not ettiğin FPS'ler (ışık dışı / ışık içi)
6. Çökme olursa `ux0:data/` içindeki en yeni `psp2core-*` dosyası
