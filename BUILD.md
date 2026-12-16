# Fenix Send to PS 01.10: PS3 derlemesi

01.10 sürümündeki kaynaklar ve arayüz varlıkları. 01.10, klasik PSL1GHT ile
PowerPC GCC 13.2.0 kullanır. PSL1GHT portlibs tarafında ya2d, tiny3d, font3d,
FreeType, zlib ve standart PS3 kütüphaneleri gerekir. PKG oluşturma için
PS3DK 0.37.8 host araçları gerekir. BearSSL kaynakları dış bağımlılıktır ve
arşive dahil değildir.

Bash üzerinde `PS3DEV` (PSL1GHT/ps3dev kök dizini), `PS3_PKG_TOOLS`
(PS3DK host araçlarının bin dizini) ve `BEARSSL_SOURCE` (BearSSL kaynak dizini)
değişkenlerini ayarlayıp `bash build-psl1ght.sh` çalıştırın.
Çıktı `build/Fenix-Send-to-PS-PS3-01.10.pkg` dosyasıdır.

Yayın derlemesinde kullanılan girdi arşivlerinin SHA-256 değerleri;

- ps3dev/PSL1GHT SDK: `1d4a518cd0afc05dd75246d71ca016d8f8aa918ba3ec452ba92b865137afe054`
- BearSSL: `6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14`

Farklı araç veya kütüphane sürümleri aynı ikiliyi üretmeyebilir. Fiziksel PS3
açılış testi henüz doğrulanmadı.

## 01.09 derleme kaydı

01.09 arşivinin derleme betiğiyle elde edilen, paketleme öncesi bağlanmış
`fenix.elf` dosyası yayın derlemesindeki ELF ile bayt bayt eşleşti.
ELF SHA-256: `5ba2f0cf8063e8d0f6f51755dec93a914e9a6867ce96cc3a88e8655fc5f77ea9`.
Yeniden oluşan PKG'nin SHA-256 değeri ise yayın PKG'siyle aynı değildir;
karşılaştırmada paket içindeki tek farklı girdi EBOOT.BIN oldu.
