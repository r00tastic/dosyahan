# Dosyahan

<p align="center"><img src="docs/logo/dosyahan-mark.png" width="96" height="96" alt="Dosyahan Ember Orb logosu"></p>

Jailbreak yapılmış PS5 konsolları için tarayıcı arayüzlü dosya yöneticisi. Dosyaları bilgisayardan, telefondan veya konsolun kendisinden yönetmek için tasarlandı. NTFS okuma/yazma, arşiv çıkarma, PKG kurulumu ve payload çalıştırmayı tek payload içinde toplar.

Dosyahan `6006` portunda bir HTTP sunucusu açar. PS5 tarayıcısından veya aynı ağdaki herhangi bir cihazdan `http://<PS5_IP>:6006/` adresine girerek kullanabilirsin. Payload ayrıca ana ekrana `DOSY00001` Media tile'ını ekler veya yeniler. Günlükler, arama verileri ve kısayollar `/data/Dosyahan` altında tutulur.

**v1.0.0** · PS5 FW **13.60** · [English](README.md)

## Ekran Görüntüleri

<table align="center">
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/home-console.png"><img src="docs/screenshots/home-console.png" alt="Dosyahan ana sayfa" width="100%"></a><br><sub><b>Ana sayfa</b> — depolama ve hızlı işlemler</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/files-console.png"><img src="docs/screenshots/files-console.png" alt="Dosyahan dosya yöneticisi" width="100%"></a><br><sub><b>Dosyalar</b> — gezinme ve aktarımlar</sub></td>
  </tr>
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/settings-console.png"><img src="docs/screenshots/settings-console.png" alt="Dosyahan ayarlar" width="100%"></a><br><sub><b>Ayarlar</b> — temalar, dil ve kumanda ipuçları</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/system-console.png"><img src="docs/screenshots/system-console.png" alt="Dosyahan sistem durumu" width="100%"></a><br><sub><b>Sistem</b> — depolama, günlükler ve NTFS ayrıntıları</sub></td>
  </tr>
  <tr>
    <td align="center" width="50%"><a href="docs/screenshots/payloads-console.png"><img src="docs/screenshots/payloads-console.png" alt="Dosyahan payloadlar" width="100%"></a><br><sub><b>Payloadlar</b> — ELF/BIN/JS dosyalarını çalıştır</sub></td>
    <td align="center" width="50%"><a href="docs/screenshots/ntfs-console.png"><img src="docs/screenshots/ntfs-console.png" alt="Dosyahan NTFS birimleri" width="100%"></a><br><sub><b>NTFS</b> — birim durumu ve okuma/yazma</sub></td>
  </tr>
</table>

<p align="center"><sub>Ekran görüntüleri: 02.12.2026 · Konsol teması · NTFS 2 TB test birimi</sub></p>

<p align="center"><sub>Ekran görüntüleri dahili mock backend ile alınmıştır; konsol verisi gösterilmez.</sub></p>

## Özellikler

- **Dosya yönetimi:** gezin, kopyala, taşı, yeniden adlandır, sil, klasör oluştur; dosya veya klasör yükle. Çift panel, ızgara/liste görünümü, ilerleme ve iptal.
- **NTFS:** temiz birimler `/__ntfs/<vol>/…` altında okuma/yazma açılır. Kirli veya desteklenmeyen birimler salt okunur kalır.
- **NTFS teşhisi:** yazma engeli artık ayrı açıklanır: kirli bayrak (Fast Startup, hazırda bekletme veya güvenli olmayan çıkarma) ya da birimin salt okunur açılması (başka uygulama, USB adaptörü veya yazma koruması).
- **Bağlı depolama:** Dosyalar araç çubuğu, takılı NTFS/USB birimini aktif panele getirir; çift panelde ikinci panele açar.
- **Güvenli çıkar:** bekleyen NTFS yazmalarını diske aktarır ve aygıtı bırakır. Birim, yeniden tarama veya yeniden takma olmadan listede görünmez.
- **PKG kurulumu:** standart `7F CNT` ve PS5 sahte `7F FIH` paketlerini PS5 deposundan veya NTFS diskten gömülü worker ile kur. İkinci bir ELF gerekmez.
- **Arşivler:** ZIP, RAR4/RAR5 ve 7z çıkar; parolalar ve parçalı arşivler dahil. Çıktı `/data` veya USB'ye gider.
- **Payloadlar:** dosya listesinden ELF/BIN/JS dosyalarını `9021` portundaki elfldr'ye gönder.
- **Arama:** yararlı bağlantı noktalarını bir kez indeksle, sonra `Ctrl+K` ile eşleşmeleri vurgulanmış şekilde ara.
- **Görüntüleyiciler:** görseller (kaydır, yakınlaştır, döndür), küçük bir metin düzenleyici ve günlük görüntüleyici.
- **Sistem:** depolama, servis durumu, NTFS teşhisi ve günlükler.

## Kurulum

Jailbreak yapılmış bir PS5 ve ELF payload gönderebileceğin bir yöntem gerekir. Genelde elfldr, `9021` portunda çalışır.

1. [Releases](https://github.com/r00tastic/dosyahan/releases) sayfasından `dosyahan.elf` dosyasını indir.
2. Konsola gönder:

   ```sh
   python3 payload_sender.py <PS5_IP> 9021 dosyahan.elf
   ```

3. `http://<PS5_IP>:6006/` adresini aç.

[ps5-payload-manager](https://github.com/itsPLK/ps5-payload-manager) veya [Blurfer](https://github.com/ItsBlurf/Blurfer) da kullanabilirsin. Dosyahan'ın kendi verileri (günlükler, arama dizini, kısayollar) `/data/Dosyahan` altında kalır.

## Notlar

- Kirli NTFS birimleri, kontrol edilene kadar **salt okunur** kalır. Dosyahan, işlem sırasında çıkarılmış bir diske yazmaz.
- ZIP çıkarma ZipCrypto destekler; AES ile şifrelenmiş ZIP dosyaları açılmaz. RAR ve 7z parolaları normal çalışır.
- Arşivler yalnızca `/data` ve USB/harici disk bağlantılarına çıkarılabilir.
- Metin düzenleyici en fazla 5 MB dosyalar içindir ve kaydetmeden önce UTF-8 doğrular.
- Web arayüzü `dosyahan.elf` içine gömülüdür; ayrıca çalıştırman gereken bir web sunucusu yoktur.

## Derleme

[ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) gerekir:

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make clean all
```

Çıktı: `dosyahan.elf`.

Web arayüzü `ui/` altında. Değiştirdikten sonra `npm install && npm run build` çalıştırıp `assets/files.html` dosyasını yenile, sonra payload'ı yeniden derle. `make inspect-imports`, ELF'in beklenen PS5 import'larını taşıdığını kontrol eder.

## Belgeler

- [NTFS desteği](docs/NTFS.md)
- [Arşiv çıkarma](docs/ARCHIVE_EXTRACTION.md)
- [Performans ve kararlılık](docs/PERFORMANCE_STABILITY.md)
- [Yükleme ayarları](docs/UPLOAD_PERFORMANCE.md)
- [Uyumluluk notları](docs/COMPATIBILITY_STRATEGY.md)
- [Değişiklik günlüğü](CHANGELOG.md)

## Emeği geçenler

Dosyahan, [ps5-payload-dev](https://github.com/ps5-payload-dev) (SDK/websrv), [UnRAR](https://www.rarlab.com/rar_add.htm) (Alexander Roshal), [miniz](https://github.com/richgel999/miniz) ve [LZMA SDK](https://www.7-zip.org/sdk.html) (Igor Pavlov) üzerine kurulu. Özyinelemeli sürükle-bırak fikri [Elf Arsenal](https://git.etawen.dev/soniciso/elf-arsenal) projesinden; [ps5upload](https://github.com/phantomptr/ps5upload) aktarım ve gezinme için iyi bir referanstı. Kumandaya uygun düzen ve PKG kurucu [owendswang/ps5-web-file-manager](https://github.com/owendswang/ps5-web-file-manager) projesinden ilham aldı.

`third_party/` altındaki üçüncü taraf kod kendi lisansını korur.

## Lisans

MIT. Tam metin: [LICENSE](LICENSE). Copyright (c) ItsBlurf ve Dosyahan katkıda bulunanları. Yazılım "olduğu gibi" sunulur; garanti verilmez.
