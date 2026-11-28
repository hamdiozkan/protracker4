# ProTracker 4.1.2 — Native Windows C++ Port Geliştirme Notları

**Geliştirici / Port:** Hamdi Özkan  
**Orijinal Kaynak:** Amiga ProTracker 4.1 (`protracker4-main`, `libpt4` C99 motoru + 68k ASM/IFF/IMP veri varlıkları)  
**Hedef Platform:** Windows (Win32 GDI + WaveOut, `1280×360` RTG Wide -> `1280×720` / Tam Ekran 1×2 ölçekli)

---

## 1. Klasör Yapısı

- `protracker4-main/` — Orijinal Amiga ProTracker 4.1 68k kaynak kodu, grafik varlıkları ve `libpt4` C99 ses motoru
- `protracker4_cpp/` — Taşınabilir (Portable) Native Windows C++ kaynak kodları ve CMake derleme klasörü (`build/`)
- `ProTracker41_Native.exe` — Derlenmiş Release çalıştırılabilir dosya
- `Modules/` — Örnek `.mod` modül dosyaları
- `pt4_config.cfg`, `pt4_paths.cfg`, `pt4_window.cfg` — Kalıcı tema, varsayılan klasör ve pencere boyutu ayar dosyaları

---

## 2. Geliştirme Aşamaları ve Mimari

### Aşama 1: Çekirdek Ses Motoru (`libpt4` + Win32 WaveOut)
- `protracker4-main/libpt4` C99 motoru (`api.c`, `load.c`, `replay.c`, `voice.c`, `tables.c`, `float.c`) Windows C++ projesine bağlandı.
- `PT4Audio` (`pt4_audio.cpp`) üzerinden `48000 Hz`, 16-bit stereo düşük gecikmeli Win32 WaveOut akışı kuruldu.
- **WaveOut Kapanış Deadlock Çözümü:** Çıkış sırasında `waveOutReset()` ile `waveOutProc` (`WOM_DONE`) callback'inin çakışıp uygulamayı kilitlemesini önlemek için `m_shuttingDown` atomik bayrağı eklendi.

### Aşama 2: Orijinal Amiga Bitmaplerinin & Fontlarının Çıkarılması
- Prosedürel/sahte butonlar tamamen kaldırıldı.
- `protracker4-main/src/data/` altındaki `IMP!` (Imploder) sıkıştırmalı IFF ILBM bitmaps ve XOR-delta Setup sayfaları çözülerek `pt4_assets_data.h` içine gömüldü:
  - `mainscreen_41.iff` (`640×138` üst panel + `STATUS:` çubuğu)
  - `credits_logo_41.bin` (`200×44` künye kartı + `HAAVARD PEDERSEN` hizasında `HAMDI OZKAN` imzası)
  - `dat_1457`..`dat_145D` (7 adet Option Page: `EDIT OPTIONS`, `SAMPLE EDITOR`, `CHORD EDITOR`, `FILTER EDITOR`, `COMMENT`, `MOD2SAMPLE`, `PATTERN EDITOR`)
  - `dat_145F` (`DISK OP.`), `dat_1460` + `setup_page1/2.bin` (`SETUP` & `SYSTEM`), `dat_1461` (`SAMPLER`), `dat_1465` (`PLST`), `dat_1466` (`INFO`), `dat_1467` (`POSEDIT`)
  - Orijinal 2-plane kalın arayüz fontu (`chip_FontBold`) ve Wide (`16×8`) / Narrow (`8×8`) Pattern fontları (`dat_146F`, temiz klasik `fontIdx = 0`)
- Sol ve sağ üst panellerin tek bir renk şemasında birleşmesi için `mainscreen_41.iff` üzerindeki mavi gölge indeksi (`3`) koyu tema gölgesine (`0`) eşlendi.

### Aşama 3: RTG Wide Pattern Editörü & Örnek Hassasiyetinde VU Metreler
- Amiga RTG Wide çözünürlüğü olan `1280×360` temel alındı (`1x` yatay, `2x` dikey ölçekleme).
- `1–32` kanal desteği eklendi: `<= 8` kanalda geniş `TRK#1ON..TRK#8ON` görünümü, `9–32` kanalda sıkıştırılmış çok kanallı görünüm.
- `libpt4` içine `vu_trig` ve `vu_peak` (`pt4_channel_vu`) eklenerek her kanalın ortasından yukarı doğru 6 satır (`48 px`) yükselen 3D bakır-bar VU metreler kalibre edildi.

### Aşama 4: 5 Modlu Visualizer ve Gerçek Zamanlı Osiloskop Akışı
- Sağ üst yarım (`640×138`) tamamen görselleştiriciye ayrıldı. Tıklayarak 5 mod arasında geçiş yapılabilir:
  1. **`ANALYZER`:** 32-band bar spektrum + tepe tutucu (`peak hold`)
  2. **`8CH SCOPES`:** 8 kanallı klasik osiloskop
  3. **`N-CH LINE SCOPES`:** `<= 8` kanalda tek satır, `9–32` kanalda otomatik 2 satırlı ızgarada gerçek zamanlı line dalga formları
  4. **`LINE SPECTRUM`:** Tüm sağ alanı kaplayan gölgeli çizgili frekans spektrumu
  5. **`STEREO LINE`:** Sol (`L`) ve Sağ (`R`) stereo ses dalgaları
- **Örnek Hassasiyetinde Scope (`pt4_channel_scope`):** `voice.c` (`pt4__mix`) içine `scope[PT4_MAXCH][512]` halka tamponu eklenerek yatay sabit çizgi sorunu giderildi; her kanal kendi gerçek 48kHz PCM dalgasını çizer.
- **AGC Normalizasyonu:** `updateSpectrum` içine dinamik `m_specAgc` ve `drawStereoLineScope` içine otomatik kazanç eklenerek spektrum ve dalga şiddetleri dengelendi.

### Aşama 5: Sampler, Setup Temaları, Disk Op. ve Pencere Yönetimi
- **Sampler:** Fare ile dalga formu üzerinde aktif alan seçimi, yeşil loop başlangıç/bitiş işaretçisi sürükleme, tekerlek ile 2x zoom ve 32 butonlu orijinal DSP paneli (`MAXIMIZE`, `NORMALIZE`, `NORMALDC`, `BOOST`, `INVERT`, `BACKWARDS`, `INTERPOL`, `CUT/COPY/PASTE`, `TUNETONE`, `UPSAMPLE/DOWNSAMPLE`).
- **Setup & Tema Sistemi:** `DEF1`–`DEF6` 6 adet özelleştirilebilir tema yuvası, sürüklenebilir `R / G / B` kaydırıcıları, dikey gökkuşağı renk spektrumu (`y = 46..96`), `SAVE CONFIG` / `LOAD CONFIG` (`pt4_config.cfg`), `TEMPO`/`SPEED`/`CHAN`/`VOLUME`/`STEREO` kontrolleri.
- **Disk Op.:** Aktif klasöre (`m_currentDir`) doğrudan `SAVE WAV` (48kHz stereo offline render), `SAVE MODULE`, `SAVE SONG`, `SAVE SAMPLE`, `RENAME FILE`, `DELETE FILE`, `MAKEDIR`, `PARENT`, tıklanabilir `FILE:` ad girişi, fare tekerleği ile liste kaydırma ve `RESET PATHS` üzerinden kalıcı varsayılan Modules/Samples klasörü (`pt4_paths.cfg`).
- **Help, Info & About:** 3 sayfalık orijinal ProTracker efekt komutları (`0xy..Fxx`, `E0x..EFx`) ve kısayollar içeren `HELP` menüsü, süre/boyut/örnek tablosu hizalanmış `INFO` menüsü ve `ABOUT` penceresi.
- **Pencere & Çıkış:** Tam ekran başlangıç, sağ üst köşe kare butonuyla Tam Ekran <-> Pencere (`1280×720`) geçişi, son pencere boyutunun `pt4_window.cfg` ile hatırlanması, sol üst çıkış noktası / `EXIT` / ana ekranda `ESC` için `REALLY QUIT PROTRACKER 4.1 ? [YES] [NO]` onay penceresi.

### Aşama 6: Android Portu ve Mobil Entegrasyon (`protracker4_android`)
- **Mimari:** SDL2 + OpenSLES + C++17 mimarisi ile `arm64-v8a` ve `armeabi-v7a` mimarilerine tam uyumlu port yapıldı.
- **Depolama ve Scoped Storage:** Android 11+ (API 30+) Scoped Storage kısıtlamasını aşmak için `MANAGE_EXTERNAL_STORAGE` izni entegre edildi.
- **Filtresiz Dosya Tarayıcı (Disk Op):** Dosya gezgininde uzantı filtrelemesi kaldırılarak dizindeki tüm dosya ve klasörlerin anında listelenmesi sağlandı.
- **Tek Tıkla Doğrudan Yükleme:** Modül modunda (`MODULES`) tıklanan `.mod`/tüm dosyalar, Sample modunda (`SAMPLES`) tıklanan `.wav` (8/16-bit, mono/stereo), Amiga IFF `8SVX` ve ham 8-bit PCM sesler ilgili sample yuvasına anında yüklenir.
- **Aktif Klasöre Kaydetme:** Modül, Song, Sample ve WAV dışa aktarma işlemleri doğrudan o an gezilen aktif klasöre (`m_currentDir`) kayıt yapacak şekilde bağlandı.
- **Android SAF Klasör Seçici & Paths Diyaloğu:** Disk Op `RESET PATHS` ve Setup (Page 2) içine entegre edilen touch-dostu diyalog; yerel Android klasör seçici (`[PICK FOLDER]`), `[USE ACTIVE]` ve hazır kısayollar (`/storage/emulated/0`, `MUSIC`, `DOWNLOAD`, `DOCUMENTS`) içerir.
- **Derleme Aracı:** Bağımsız `build_apk.ps1` PowerShell scripti ile CMake, Clang, Ninja, aapt2, d8 ve apksigner adımları otomatikleştirildi.

---

## 3. Derleme Talimatları

### Windows Masaüstü (CMake / MSVC):
```powershell
cmake -S "protracker4_cpp" -B "protracker4_cpp/build"
cmake --build "protracker4_cpp/build" --config Release
Copy-Item -Force "protracker4_cpp/build/Release/ProTracker41_Native.exe" "ProTracker41_Native.exe"
```

### Android APK Derleme:
```powershell
powershell -ExecutionPolicy Bypass -File "protracker4_android\build_apk.ps1"
# Çıktı: protracker4_android\ProTracker41_Android.apk
```
