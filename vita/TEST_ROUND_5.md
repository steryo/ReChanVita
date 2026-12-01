# ReChanVita test turu 5 (2026-11-28)

VPK: `ReChanVita.vpk`. Üstüne kur, silmeye gerek yok. Dosya oluşturmak yok.

Bu build'de yeni:
- **Jackie'deki noktalı gürültü için düzeltme.** Kolda, saçta ve yüzde görünen noktalar bekleniyor ki artık çıkmasın.
- **Başlık ekranında parlama ve ışık hüzmeleri kapalı.** Logo ve altın kıvılcımlar duruyor. FPS'in 60'a çıkması bekleniyor.
- **Bölüm için ölçüm.** Bölümün neden 45 FPS'te kaldığını log'da ayrıntılı göreceğiz.

## Adımlar (yaklaşık 10 dakika)

1. **Başlık ekranı:** "Press any button" ekranında 10 saniye bekle. FPS'i yaz.
2. **Hub:** Jackie'ye yakın, kolu ve saçı görünecek şekilde ekran görüntüsü al.
   Noktalar duruyor mu, yaz. Hub'ın genelinde eksik, titreyen ya da uzakta
   kaybolan bir şey var mı, ona da bak.
3. **Bölüm:** Bir bölüme gir (geçen turdaki 45 FPS'lik bölüm olursa iyi olur).
   60 saniye normal oyna: koş, dövüş, kamerayı çevir. FPS'in en düşük ve
   genelde kaç olduğunu yaz. Jackie'nin yakından bir ekran görüntüsünü al.
4. Bölümde garip görünen her şeyi yaz: titreyen yüzey, uzakta kaybolan bina,
   bir şeyin başka bir şeyin önüne geçmesi gibi.

L+R+Select test görünümleri hâlâ var, ama bu turda gerek yok.

## Gönderilecekler

`ux0:data/rechan/` içinden:

1. `pddi_vita.log`
2. `rechan.log`
3. Ekran görüntüleri
4. Not ettiğin FPS'ler
5. Çökme olursa `ux0:data/` içindeki en yeni `psp2core-*` dosyası
