# Fenix Send to PS 01.13: PS3 derlemesi

Fenix Send to PS 01.13, klasik PSL1GHT ile
PowerPC GCC 13.2.0 kullanır. PSL1GHT portlibs tarafında ya2d, tiny3d, font3d,
FreeType, zlib ve standart PS3 kütüphaneleri gerekir. PKG oluşturma için
PS3DK 0.37.8 host araçları gerekir. BearSSL kaynakları dış bağımlılıktır ve
arşive dahil değildir.

Bash üzerinde `PS3DEV` (PSL1GHT/ps3dev kök dizini), `PS3_PKG_TOOLS`
(PS3DK host araçlarının bin dizini) ve `BEARSSL_SOURCE` (BearSSL kaynak dizini)
değişkenlerini ayarlayıp temiz bir çalışma dizininde `bash build-psl1ght.sh` çalıştırın.
Çıktı `build/Fenix-Send-to-PS-PS3-01.13.pkg` dosyasıdır.

## Grafik başlatma ve açılış kaydı

Linux üzerinde Git ve curl gerekir. `tools/build-tiny3d.sh`, Tiny3D'nin
[`f4ff639` sürümünden](https://github.com/wargio/tiny3D/commit/f4ff63944c2a3220860f26f51e1fa55c7690e6c9)
gereken dosyaları indirip Git nesne kimliklerini doğrular. `tiny3d.c` ve
`commands.c` yeniden derlenir ve SDK içindeki arşivden önce bağlanır.
Bu adım ilk karedeki RSX bellek yazmalarının hizasını korur.

`/dev_hdd0/game/PSDROP001/USRDIR/boot.log` her açılışta sıfırlanır.
Son satır, uygulamanın ulaştığı son aşamayı gösterir. Alıcı hazır
olduğunda açılış koruması devreden çıkar. Güncelleme ekranında ise
tamamlanan kareler süreyi yeniler ve dosyaya tekrar tekrar yazılmaz.

## Derleme girdileri

Yayın derlemesinde kullanılan arşivlerin SHA-256 değerleri

- ps3dev/PSL1GHT SDK: `1d4a518cd0afc05dd75246d71ca016d8f8aa918ba3ec452ba92b865137afe054`
- PS3DK 0.37.8 Linux araçları: `a9d2c4fbdea0a7597624a069a46548fbd2ba30bbd6119956834f8f77bbe8109d`
- BearSSL: `6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14`

Farklı araç veya kütüphane sürümleri aynı ikiliyi üretmeyebilir. RSX test paketi
fiziksel PS3’te `21 ready` aşamasına ulaştı.

## 01.09 derleme kaydı

01.09 arşivinin derleme betiğiyle elde edilen, paketleme öncesi bağlanmış
`fenix.elf` dosyası yayın derlemesindeki ELF ile bayt bayt eşleşti.
ELF SHA-256: `5ba2f0cf8063e8d0f6f51755dec93a914e9a6867ce96cc3a88e8655fc5f77ea9`.
Yeniden oluşan PKG'nin SHA-256 değeri ise yayın PKG'siyle aynı değildir;
karşılaştırmada paket içindeki tek farklı girdi EBOOT.BIN oldu.
