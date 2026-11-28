# ProTracker 4.1.2 — Windows C++ sürümü

Bu depo, Amiga'daki ProTracker 4.1.2'nin Windows'a taşınmış halidir. Program Tom Beyer, Oliver Ickler, Haavard Pedersen ve Andreas Wendorf (Akustikrausch) tarafından yazılmıştır. Windows sürümü C++17, Win32 ve C99 ile derlenmektedir.

## Öne çıkanlar

1. **Arayüz ve grafikler**
   - Amiga ProTracker'ın `mainscreen_41.iff` resmi, renk paletiyle birlikte 32 bit ARGB tamponuna gömülmüştür.
   - Orijinal 5×8 ve 6×8 bitmap fontlar (`chip_FontNormal` ve `chip_FontBold`) piksel piksel çizilmektedir. Bu fontlar `chipdata.asm` içindeki veriden alınmıştır.
   - `dat_1436` tablosundaki 59 butonun yeri ve işi korunmuştur. Bunlar Play, Stop, Pattern, Record, Edit, pozisyon kontrolleri, sample kontrolleri, Sampler, Disk Op, Setup, Help ve About olarak taşınmıştır.

2. **Ses motoru (`libpt4`)**
   - ProTracker 4.1'in 68000 assembly çaları, C99 ile yazılmış `libpt4` motoruna taşınmıştır.
   - 1 ile 32 kanal arasında çalınmaktadır. Tanınan imzalar `M.K.`, `M!K!`, `4CHN`, `8CHN`, `OCTA`, `CD81`, `FLT8` ve `1CHN` ile `32CH` arasında bırakılmıştır. 15 sample'lı modüller de açılmaktadır.
   - ProTracker 4.1'e özel efektler durmaktadır: `PT4X` bloğu (32. ile 63. sample), `DYN` volume zarfları, `81y` ile `87y` arasındaki alt efektler, 020 software mixer, Paula LRRL pan ve AmiGUS wide modları eklenmiştir.

3. **Ses çıkışı ve görselleştiriciler**
   - Ses, Win32 `waveOut` ile 48 kHz, 16 bit stereo ve birden fazla tamponla akıtılmaktadır.
   - Her kanalın osiloskobu çalarken çizilmektedir.
   - VU metreler tepeyi tutmaktadır ve yavaşça sönmektedir.

4. **Pattern editörü**
   - Pattern 64 satır olarak kurulmuştur. İmleç satırı ortada ve ters renkte durmaktadır.
   - Klavye dizilimi Amiga ProTracker'daki gibi bırakılmıştır. Z–M alt oktav, Q–U üst oktav olarak kullanılmaktadır.
   - Oktav seçilmektedir, nota yazılmakta ve silinmektedir, satır eklenmekte veya çıkarılmaktadır.
   - Efekt ve parametreler hex olarak düzenlenmektedir.

5. **Dosya**
   - Bir `.mod` dosyası pencereye bırakılınca parça yüklenmekte ve çalmaya başlamaktadır.
   - Dosya, Windows'un kendi penceresinden (`Ctrl+O`) veya Disk Op'tan da açılabilmektedir.
   - Düzenlenen modül `.mod` olarak kaydedilebilmektedir (`Ctrl+S`).

## Klavye kısayolları

| Tuş | İş |
| :--- | :--- |
| **SPACE** | EDIT modunu açmaktadır veya kapatmaktadır. Çalma sırasında durdurmaktadır. |
| **F5** | Şarkıyı baştan çalmaktadır. |
| **F6** | Seçili pattern'i çalmaktadır. |
| **F8 / ESC** | Çalmayı durdurmaktadır. |
| **F1** | Yardımı açmaktadır. |
| **F2** | Hakkında penceresini açmaktadır. |
| **F3** | Sampler'ı açmaktadır. |
| **F4** | Disk Op'u açmaktadır. |
| **CTRL + O** | Modül dosyası açmaktadır. |
| **CTRL + S** | Modülü kaydetmektedir. |
| **Z - M** | Alt oktavı çalmaktadır (C-1 .. B-1). |
| **Q - U** | Üst oktavı çalmaktadır (C-2 .. B-2). |
| **Ok tuşları** | Satır, kanal ve alanlar arasında gezmektedir. |
| **PAGE UP / DOWN** | 16 satır yukarı veya aşağı atlamaktadır. |
| **HOME / END** | Satır 00'a veya satır 63'e gitmektedir. |
| **DELETE / BACKSPACE** | Notayı veya hücreyi temizlemektedir. |
| **INSERT** | Yeni satır eklemektedir. |

## Derleme

Program harici bir DLL istememektedir. Kullandığı Windows parçaları `gdi32`, `user32`, `winmm`, `shell32` ve `comdlg32` olarak bırakılmıştır. Hazır kurulum dosyası [sürüm sayfasına konulmuştur](https://github.com/hamdiozkan/protracker4/releases/tag/v4.1.15).

Kaynaktan derlemek için:

```cmd
cd protracker4_cpp
mkdir build
cd build
cmake .. -G "Visual Studio 15 2017"
cmake --build . --config Release
```

Çıkan dosya `protracker4_cpp/build/Release/ProTracker41_Native.exe` olmaktadır.
