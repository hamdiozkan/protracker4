# ProTracker 4.1.2 — Windows portu

Amiga müzik tracker'ı **ProTracker 4.1.2**'nin (Tom Beyer, Oliver Ickler, Haavard Pedersen ve Andreas "Akustikrausch" Wendorf) Windows için native C++ portu. Arayüz, grafikler ve çalma kuralları aslına sadık tutulur. Derleme: C++17, Win32, C99. Ses motoru `libpt4`.

Orijinal Amiga programının tam açıklaması: [protracker4-main/README.md](protracker4-main/README.md).
Geliştirme notları: [CHANGELOG.md](CHANGELOG.md), [GELISTIRME_NOTLARI.md](GELISTIRME_NOTLARI.md).
Modül formatı: [protracker4-main/docs/PT41_FORMAT.md](protracker4-main/docs/PT41_FORMAT.md).
Amiga kılavuzları: [ProTracker41/ReadMe.txt](ProTracker41/ReadMe.txt), [ProTracker41/WhatsNew.txt](ProTracker41/WhatsNew.txt), [ProTracker41/ProTracker4.1.guide](ProTracker41/ProTracker4.1.guide).

## Ekran önizlemeleri

| Tracker + Playlist | Radio Modu |
| :---: | :---: |
| ![Tracker ve Playlist](screenshots/new/trcker+plist.png) | ![Radio Modu](screenshots/new/radio.png) |

| Mini Player | Player + 10-Band Equalizer | Player + Playlist |
| :---: | :---: | :---: |
| ![Mini Player](screenshots/new/player.png) | ![Player ve 10-Band Equalizer](screenshots/new/player+equ.png) | ![Player ve Playlist](screenshots/new/player+plist.png) |

## Ne yapar

1. **Amiga arayüzü ve grafikler.** Orijinal `mainscreen_41.iff` grafikleri, renk paleti ve pikseller 32-bit ARGB tamponuna gömülüdür. `chipdata.asm` içindeki 5x8 / 6x8 ProTracker fontu piksel piksel çizilir. Orijinal buton tablosundaki Play, Stop, Pattern, Record, Edit, Pos/Patt/Len, sample kontrolleri, Sampler, Disk Op, Setup, Help ve About aynı yerlerdedir.

2. **libpt4 ses motoru.** 68000 replayer'ın C99 portu. 1–32 kanal: `M.K.`, `M!K!`, `4CHN`, `8CHN`, `OCTA`, `CD81`, `FLT8`, `1CHN`–`32CH` ve 15 sample'lı modüller. PT4X (32–63 ekstra sample), DYN zarflar, `81y`–`87y` alt efektleri, 020 yazılım mikseri, Paula LRRL pan ve AmiGUS wide yolu.

3. **Ses ve göstergeler.** Win32 `waveOut`, 48 kHz, 16-bit stereo, çoklu tampon. Kanal başına osiloskop. Tepe tutan, sönen LED VU metreler.

4. **Pattern editörü.** 64 satır, ortalanmış imleç. Amiga piyano dizilimi: Z–M alt oktav, Q–U üst oktav. Oktav, nota, silme, satır ekleme ve kaydırma, hex efekt ve parametre.

5. **Disk.** `.mod` dosyasını pencereye bırakarak açma. `Ctrl+O` veya Disk Op. `Ctrl+S` ile `.mod` kaydetme.

Ayrıntılı port notu: [README_PORT.md](README_PORT.md).

## Klavye

| Tuş | İşlev |
| :--- | :--- |
| **SPACE** | EDIT aç/kapa, ya da çalmayı durdur |
| **F5** | Şarkıyı baştan çal |
| **F6** | Seçili pattern'i çal |
| **F8 / ESC** | Durdur |
| **F1** | Yardım |
| **F2** | Hakkında |
| **F3** | Sampler |
| **F4** | Disk Op |
| **CTRL + O** | Modül aç |
| **CTRL + S** | Modül kaydet |
| **Z – M** | Alt oktav (C-1 .. B-1) |
| **Q – U** | Üst oktav (C-2 .. B-2) |
| **Ok tuşları** | Satır, kanal ve alan |
| **PAGE UP / DOWN** | 16 satır |
| **HOME / END** | Satır 00 / 63 |
| **DELETE / BACKSPACE** | Hücreyi temizle |
| **INSERT** | Satır ekle |

## Derleme

Yalnızca Windows API: `gdi32`, `user32`, `winmm`, `shell32`, `comdlg32`. Hazır `exe` depoya konmaz; derleme üretir.

```cmd
cd protracker4_cpp
mkdir build
cd build
cmake .. -G "Visual Studio 15 2017"
cmake --build . --config Release
```

Çıktı: `protracker4_cpp/build/Release/ProTracker41_Native.exe`.

## Lisanslar

Üç metin de depodadır. Özet, metnin yerine geçmez.

**ProTracker kaynak koşulları** — [LICENSE](LICENSE) ve [protracker4-main/LICENSE](protracker4-main/LICENSE).

ProTracker (C) 1990 Lars Hamre, 1992–93 CryptoBurners, 1994–98 Tom Beyer, Oliver Ickler. 4.1 ekleri (C) 2026 Akustikrausch (Andreas Wendorf). Orijinal parçalar yazarlarında kalır.

Tom Beyer, ProTracker 4 kaynağını şu şartla açmıştır: kaynak, çalıştırılabilirin About kutusunda **bütün** geliştiricilerin adları göründüğü sürece kullanılabilir. ProTracker 4.1 bu şartı sürdürür. ProTracker 3.15, CryptoBurners tarafından public domain olarak yayımlanmıştır.

Serbest, ticari olmayan hobi projesidir. About kutusundaki adlar durdukça kopyalanıp paylaşılabilir. Satılamaz. Olduğu gibi verilir; garanti yoktur.

8 kanal mikseri (`src/engine/mixer.asm`, `src/engine/mix68k.asm`) aynı dosyada ayrıca MIT ile de sunulur. Geri kalanı ProTracker koşullarındadır.

**libpt4** — zlib. [protracker4_cpp/libpt4/LICENSE](protracker4_cpp/libpt4/LICENSE) ve [protracker4-main/libpt4/LICENSE](protracker4-main/libpt4/LICENSE).

Copyright (C) 2026 Tom Beyer, Oliver Ickler, Haavard Pedersen, Akustikrausch (Andreas Wendorf). Herhangi bir amaçla, ticari kullanım dahil, kullanılabilir, değiştirilebilir ve dağıtılabilir. Kökeni yanlış gösterilemez; değiştirilmiş sürümler açıkça belirtilir; bu uyarı kaynaktan silinemez.

## Krediler

ProTracker 4.1: Tom Beyer, Oliver Ickler, Haavard Pedersen ve Akustikrausch (Andreas Wendorf). 3.15: CryptoBurners. ProTracker: Lars Hamre ve Amiga Freelancers.
