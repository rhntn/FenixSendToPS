# Building Fenix Send to PS for PS3

This tree contains the 01.08 PS3 source, browser UI, package resources, icons, fonts and the TLS wrapper.

## Build on Windows

The 01.08 release was built with PS3DK 0.37.8 and ya2d_ps3 at commit `cd1dfd05d578d7d2d955b1fd095b58d2ce70af69`. Run `build-windows.ps1` with `-Sdk` pointing to the SDK directory and `-Ya2d` pointing to the dependency's `libya2d` directory. `-Output` sets the output location and defaults to `dist`. The script produces a debug PKG and a finalized PS3 HEN PKG.

- [PS3DK](https://github.com/FirebirdTA01/PS3DK)
- [ya2d_ps3 revision](https://github.com/bucanero/ya2d_ps3/tree/cd1dfd05d578d7d2d955b1fd095b58d2ce70af69)

The prebuilt PowerPC TLS archive is in `lib/`. To rebuild it with [BearSSL 0.6](https://bearssl.org/bearssl-0.6.tar.gz), pass the SDK directory, extracted BearSSL directory and an output directory to `build-tls.ps1` using `-Sdk`, `-BearSslSource` and `-Output`. Copy the resulting `libfenix_tls.a` to `lib/`.

Edit `web/index.html` to change the browser UI, then run `node tools/embed-web.cjs` to update the embedded page. The console UI is in `source/main.c` and `source/gfx.c`. Package resources are in `pkgfiles/`, and `branding/` contains the logo assets. Third-party notices are kept alongside their assets.

The PSL1GHT Makefile is retained for reference. The Windows script is the verified release build.

## Türkçe

01.08 kaynak kodu, web arayüzü ve paket varlıkları bu depoda. Windows’ta `build-windows.ps1` betiğine PS3DK konumunu `-Sdk`, ya2d_ps3 içindeki `libya2d` konumunu `-Ya2d` ile verin. Çıktı konumunu `-Output` ile değiştirebilirsiniz. Web arayüzünü `web/index.html` dosyasında düzenleyip `node tools/embed-web.cjs` ile pakete gömülecek başlığı güncelleyin.
