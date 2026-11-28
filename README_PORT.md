# ProTracker 4.1.2 — Native C++ Port

Bu proje, efsanevi Amiga müzik tracker uygulaması **ProTracker 4.1.2**'nin (Tom Beyer, Oliver Ickler, Haavard Pedersen ve Andreas "Akustikrausch" Wendorf) A'dan Z'ye birebir aslına sadık kalınarak modern ve bağımsız **Native C++ (C++17 / Win32 / C99)** mimarisine komple port edilmiş halidir.

---

## 🚀 Öne Çıkan Özellikler

1. **Birebir Amiga Arayüzü ve Grafikler:**
   - Amiga ProTracker'ın orijinal `mainscreen_41.iff` ILBM grafikleri, renk paletleri ve pikselleri native 32-bit ARGB tamponuna gömülmüştür.
   - Amiga donanımına (`chipdata.asm`) ait orijinal 5x8 / 6x8 ProTracker bitmap fontu (`chip_FontNormal` ve `chip_FontBold`) piksel piksel işlenmektedir.
   - Orijinal `dat_1436` tablosundaki 59 adet buton koordinatı ve fonksiyonu (Play, Stop, Pattern, Record, Edit, Pos/Patt/Len kontrolleri, Sample kontrolleri, Sampler, Disk Op, Setup, Help, About) birebir port edilmiştir.

2. **Bit-Exact Ses Motoru (libpt4):**
   - ProTracker 4.1'in 68000 assembly kodundan port edilen resmi bit-exact `libpt4` C99 replayer motoru entegre edilmiştir.
   - 1'den 32 kanala kadar destek (`M.K.`, `M!K!`, `4CHN`, `8CHN`, `OCTA`, `CD81`, `FLT8`, `1CHN`..`32CH`, 15-sample).
   - ProTracker 4.1'e özel tüm genişletilmiş efektler:
     - `PT4X` bloğu (32..63 arası ekstra sample'lar)
     - `DYN` volume zarfları (envelopes)
     - `81y` - `87y` alt efektleri (invert, backwards play, tempo jump vb.)
     - 020 software mixer, Paula LRRL panning ve AmiGUS wide modları.

3. **Gerçek Zamanlı Düşük Gecikmeli Ses & Görselleştiriciler:**
   - Saf Win32 `waveOut` API'si ile 48.000 Hz 16-bit stereo çoklu tamponlu (multi-buffer) ses akışı.
   - Her kanal için gerçek zamanlı osiloskop (waveform oscilloscope) çizimi.
   - Tepe algılamalı ve sönümlemeli (decay) LED VU metreler.

4. **Kapsamlı Pattern & Tracker Editörü:**
   - 64 satırlık pattern görünümü, ortalanmış imleç satırı (inverted cursor bar).
   - Standart Amiga ProTracker piyano klavye dizilimi (Z-M alt oktav, Q-U üst oktav).
   - Oktav seçimi, nota ekleme, silme, satır kaydırma (insert/delete row).
   - Efekt ve parametreleri hex formatında düzenleme.

5. **Sürükle-Bırak (Drag & Drop) ve Disk İşlemleri:**
   - Herhangi bir `.mod` dosyasını doğrudan pencereye sürükleyip bırakarak anında yükleyebilir ve çalabilirsiniz.
   - Standart Windows dosya seçici (`Ctrl+O`) veya yerleşik `DISK OP` ekranı.
   - Düzenlenen modülleri standart `.mod` formatında dışa aktarma (`saveModule` / `Ctrl+S`).

---

## 🎮 Klavye Kısayolları

| Tuş | İşlev |
| :--- | :--- |
| **SPACE** | EDIT modunu açar/kapatır ya da çalmayı durdurur |
| **F5** | Şarkıyı baştan çal (Play Song) |
| **F6** | Seçili pattern'i çal (Play Pattern) |
| **F8 / ESC** | Çalmayı durdur (Stop) |
| **F1** | Yardım Ekranı (Help Screen) |
| **F2** | Hakkında Ekranı (About Screen) |
| **F3** | Sampler Ekranı (Waveform Viewer) |
| **F4** | Disk İşlemleri (Disk Op) |
| **CTRL + O** | Modül dosyası aç (`.mod`) |
| **CTRL + S** | Modül dosyasını kaydet |
| **Z - M** | Alt Oktav Notaları (C-1 .. B-1) |
| **Q - U** | Üst Oktav Notaları (C-2 .. B-2) |
| **Ok Tuşları** | Satır, kanal ve alanlar arası gezinme |
| **PAGE UP / DOWN** | 16 satır yukarı / aşağı atla |
| **HOME / END** | Satır 00 / Satır 63'e git |
| **DELETE / BACKSPACE** | Notayı veya hücreyi temizle |
| **INSERT** | Yeni satır ekle (Insert Row) |

---

## 🛠️ Derleme ve Çalıştırma

Uygulama hiçbir harici DLL ya da üçüncü parti kütüphaneye ihtiyaç duymaz (yalnızca standart Windows API'leri: `gdi32`, `user32`, `winmm`, `shell32`, `comdlg32`).

### Hazır Çalıştırılabilir Dosya:
Pencereyi doğrudan çalıştırmak için klasördeki:
`ProTracker41_Native.exe` dosyasına çift tıklayabilirsiniz.

### Yeniden Derlemek İçin (CMake & MSVC):
```cmd
cd protracker4_cpp
mkdir build
cd build
cmake .. -G "Visual Studio 15 2017"
cmake --build . --config Release
```
Çıkan binary `protracker4_cpp/build/Release/ProTracker41_Native.exe` olacaktır.
