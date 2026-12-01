# ReChanVita test turu 7 (2026-12-01)

VPK: `ReChanVita.vpk`. Üstüne kur, silmeye gerek yok. Dosya oluşturmak yok.

Bu build'de yeni:
- **Bölüm FPS'i:** Dünya geometrisi artık her karede baştan kurulmuyor, bir kere
  kurulup ekran kartında tutuluyor. Bölümde FPS'in yükselmesi bekleniyor.
- **Ölçüm:** Log artık her saniye kaç karakter çizildiğini, kaçının ışık
  altında olduğunu ve karakterlerin ne kadar sürdüğünü yazıyor.
- **Otomatik kayıt:** Oyun başladıktan 20 saniye sonra VRAM kaydı kendiliğinden
  alınıyor. L+R+Select'e basmaya gerek yok.

## Adımlar (yaklaşık 10 dakika)

1. **Hub, Jackie yakın planda:** Hub'a gir ve kamerayı Jackie'ye yaklaştır. Kolu
   ve saçı ekranda büyük görünsün. Hiçbir tuşa basmadan **30 saniye** öyle
   bekle; kayıt bu sırada kendiliğinden alınır. Sonra PS tuşuyla bir ekran
   görüntüsü al.
2. **Bölüm:** Geçen turdaki bölüme gir. Önce ışıklı bölgenin dışında 20 saniye,
   sonra FPS'in düştüğü ışıklı bölgede 20 saniye dur. İkisinde de FPS'i yaz.
   Ekranda düşman var mıydı, onu da yaz.
3. **Bak ve yaz:**
   - Duvar, zemin ya da bina eksik mi, yanıp sönüyor mu?
   - Kamera dönerken yüzeyler bir an kayboluyor mu?
   - Hareketli dokular hâlâ hareket ediyor mu (su, yanıp sönen ışık, akan şeyler)?

## Gönderilecekler

`ux0:data/rechan/` içinden:

1. `pddi_vita.log`
2. `rechan.log`
3. `vram_dump.bin`, `vram_dump.bin.atlas`, `vram_dump.bin.entries.txt`,
   `vram_dump.bin.screen` (dördü de)
4. Ekran görüntüleri
5. Not ettiğin FPS'ler (ışık dışı / ışık içi) ve düşman olup olmadığı
6. Çökme olursa `ux0:data/` içindeki en yeni `psp2core-*` dosyası
