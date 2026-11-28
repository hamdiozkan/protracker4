# Protracker 4.1 Windows Edition

ProTracker 4.1.2'nin Windows için yazılmış native sürümü. C++17, Win32 ve `libpt4`. Piksel piksel Amiga yüzü, 48 kHz'de 32 kanala kadar ses, ve o yüzün arkasına eklenen bir enstrüman stüdyosu: SoundFont, yerleşik synthesizer, VST2 ve on sekiz efekt.

## Ekran görüntüleri

![Ana ekran, 32 kanal ve analyzer](screenshots/01-ana-ekran.jpg)

*Ana ekran. 32 kanal, kanal VU'ları ve analyzer.*

![Setup: 32 kanal, 48 kHz WaveOut](screenshots/02-setup.jpg)

*Setup. 32 kanal, miks 48 kHz, çıkış Win32 WaveOut.*

![Disk Op ve 32 kanal osiloskop](screenshots/03-diskop.jpg)

*Disk Op. XM, S3M ve IT aynı listede; sağda 32 kanal osiloskop.*

![Sampler ve çizgi spektrum](screenshots/04-sampler.jpg)

*Sampler ve çizgi spektrum.*

![Piyano ve 32 kanal çizgi osiloskop](screenshots/05-piyano.jpg)

*Piyano açık. Çalan nota yeşil; üstte 32 kanalın çizgi osiloskopları.*

## Video

[![Protracker 4.1 Windows Edition](https://img.youtube.com/vi/zddEao1E-P0/hqdefault.jpg)](https://www.youtube.com/watch?v=zddEao1E-P0)

## İndir

Hazır programlar [v4.1.15 Assets](https://github.com/hamdiozkan/protracker4/releases/tag/v4.1.15) bölümünden iner.

- [Protracker41-Windows-Edition-x64.exe](https://github.com/hamdiozkan/protracker4/releases/download/v4.1.15/Protracker41-Windows-Edition-x64.exe)
- [Protracker41-Windows-Edition-x86.exe](https://github.com/hamdiozkan/protracker4/releases/download/v4.1.15/Protracker41-Windows-Edition-x86.exe)

Geliştirme günlüğü: [CHANGELOG.md](CHANGELOG.md). Port notları: [README_PORT.md](README_PORT.md).

## Yüz hâlâ ProTracker

Ana ekran orijinal `mainscreen_41.iff` grafiği, 5×8 / 6×8 bitmap font ve aynı buton yerleriyle çizilir. Setup, Sampler, Disk Op, Help ve seçenek sayfaları da orijinal ILBM varlıklarından gelir. Üstte kırmızı tutamaçlı bir master volume vardır; şarkının, SoundFont'un, synth'in, VST'nin ve sample önizlemenin üstüne birden biner. Sağ tık sesi %100'e alır.

Pencere tam ekran başlar. Kenarlıksız tam ekran ile 1280×720 pencere arasında geçilir, son boyut `pt4_window.cfg` ile hatırlanır. Kare önce bellekte kurulup tek seferde basılır; yüksek çözünürlükte buton araları yanıp sönmez.

## Otuz iki kanal, kulakta doğru perde

`libpt4`, ProTracker 4.1 replayer'ının C99 portudur. Klasik 4 kanal Paula yolu, 5–8 kanal mikseri ve 9–32 kanal geniş yol aynı motordadır. Çıkış Win32 `waveOut` ile 48 kHz, 16-bit stereodur.

Hücre notası 1..120'dir. `49` klasik C-1, `84` B-3, `61` sample'ın kendi hızı. Klavyedeki oktav −3 ile 6 arasındadır. Notaların hepsi 49..84 içindeyse parça klasik MOD gibi, bit bit aynı çalar. Dışarı taşan notalar `.mod` kaydında oktav katlanır ve durum çubuğu kaç tanesinin katlandığını söyler.

## Beş görselleştirici

Sağ üst yarı görselleştiriciye aittir. Tıklayınca beş mod döner:

1. **Analyzer.** 32 bant, tepe tutan çubuklar.
2. **8 kanal osiloskop.** Klasik şeritler.
3. **Çok kanal çizgi osiloskop.** 8 kanala kadar tek satır, 9–32 kanalda iki satırlık ızgara. Her kanal kendi 48 kHz dalgasını çizer.
4. **Çizgi spektrum.** Sağ alanı dolduran gölgeli frekans çizgisi.
5. **Stereo çizgi.** Sol ve sağ, ayrı ayrı.

Şarkı durmuşken klavyeden, piyanodan, VST'den, SoundFont'tan veya synth'ten çalınan nota da bu ekranları oynatır. Canlı nota yalnızca imlecin durduğu kanalın osiloskopunu ve VU'sunu hareket ettirir. Analyzer miksin tamamını göstermeye devam eder. MIDI, SF2 ve VST kanalları da kendi osiloskop ve VU'larına sahiptir.

## Ekran piyanosu

Altta sekiz oktavlık bir piyano durur. Desen oktavları (C-1..B-3) ortadadır; altta üç oktav, üstte C-4..B-6. Çalarken seçili sample'ın ve aktif kanalın duyduğu tuşlar yeşil yanar, elle basılan tuş sarıdır. EDIT açıksa piyano notayı aktif kanala yazar.

Piyanonun yüksekliği üst kenarından sürüklenir (44..150 piksel); pattern alanı ona göre nefes alır. EDIT OPTIONS'ta mini piyano ikonlu **PIANO: ON / OFF** anahtarı vardır. Tekerlek piyanoyu kaydırır.

**MULTI** artık “kaç satır inileceği”dir, 0..32. Nota girdikten sonra aşağı ok aynı kanalda o kadar iner, sağ ok bir sonraki kanala geçip yine o kadar iner. Şarkıda sonraki pattern varsa oraya taşar, yoksa başa sarar. Piyanodan kayıt da aynı kurala uyar.

## Açtığı ve yazdığı formatlar

Tek listeden açılır, tek menüden kaydedilir: `.mod`, `.xmod`, `.xm`, `.s3m`, `.it`, `.mid`. Pencereye bırakmak da yeter.

- **MOD.** `M.K.`'dan `32CH`'ye, 15 sample'lı modüller, PT4X (32..63. sample), DYN zarflar, `81y`–`87y`.
- **XM.** 8 ve 16 bit, delta, ADPCM4, ping-pong loop, volume sütunu, efekt hafızası, `G`–`Z` geniş efektler. C-0..B-7 perdesi korunur. 22 kHz ve 44.1 kHz sample'lar doğru perdeye çekilir. 31 slottan fazla enstrüman akıllıca sığdırılır. 64 satırdan uzun pattern'ler bölünür.
- **S3M ve IT.** PCM, efekt harfleri, IT214/IT215 sıkıştırma, 8/16 bit, delta, 64 kanala kadar içeri, 32 kanala kadar dışarı.
- **MIDI.** Type 0 ve Type 1. Tempo, program, banka, velocity, 10. kanal davul. Parça SMF Type 1 olarak da yazılır. Genel SoundFont tanımlıysa enstrümanlar oradan gelir, yoksa yerleşik synth devreye girer.
- **XMOD.** Bu sürümün kendi dosyası: şarkı, pattern'ler, 64 enstrümanın PCM'i, synth / SF2 / VST atamaları ve 32 kanalın efekt zinciri tek dosyada.
- **WAV.** 48 kHz, 16-bit stereo, offline. Parçada VST, SoundFont, synth veya efekt varsa onlar da mikse girer.

MOD veya XM olarak dışa aktarırken PCM'i boş olan SF2, synth ve VST enstrümanları C-2'de 8-bit sample'a pişer. Klasik bir ProTracker onları da çalar.

## Enstrümanlar

Ana ekrandaki **INSTR** 63 slotu listeler: ad, tür (PCM, SF2, synth, VST) ve uzunluk. Tıkla, o slot aktif olur. Çift tık, SoundFont, synth veya VST penceresini açar. Sağ tık adı değiştirir. Enstrüman, parametreler, kanal efekti, efekt parametreleri, slotu yeniden adlandırma ve temizleme bu ekrandadır.

Şarkı adı, sahibi, süre, pattern ve sample sayıları ayrı bir **SONG INFO** penceresindedir. Disk Op'taki SHOW INFO ve INSTR'daki SONG INFO onu açar.

### SoundFont 2

Harici bir SoundFont kütüphanesi yoktur; `.sf2` dosyasını program kendi okur. Bir font seçilince ilk preset atanır ve panel açılır. `<` `>` ile preset değişir, ortaya basınca banka ve preset listesi sayfalanır. **GENERAL SF2** değişince parçadaki bütün SF2 enstrümanları yeni fonta geçer; banka ve preset duruyorsa korunur.

### Yerleşik synthesizer

Sekiz ses, yirmi parametre, on bir kategoride 222 hazır preset. Kaydırıcılar sayı kutusu değil: tutup çekilir, etiket `SAW` veya `LOWPASS` gibi okunur.

### VST2

32-bit ve 64-bit eklenti.host. Eklenti penceresi öndeyken PC klavyesinden nota çalınır. Kanalın çıkışı kendi osiloskopuna ve VU'suna yazılır.

### On sekiz efekt

Reverb, delay, chorus, flanger, phaser, distortion, bitcrusher, EQ, compressor, auto-filter, tremolo ve kardeşleri. Efekt kanala zincirlenir, WAV render'a da girer.

## Sampler

Dalga formunun üstünde fareyle bölge seçilir. Yeşil loop başlangıcı ve bitişi sürüklenir. Tekerlek 2× yakınlaştırır. Paneldeki işler durur: maximize, normalize, DC, boost, invert, backwards, interpol, cut, copy, paste, tunetone, upsample, downsample.

## Disk Op

Dört kolon, on bir satır. LOAD ve SAVE satır satır durur: WAV, module, song, track, sample, pattern. VST, SF2, synth ve FX aynı ızgaradadır; seçili dosya `.dll` veya `.sf2` ise doğrudan açılır. Listenin tepesindeki `..` bir yukarı çıkar. Sağda kırmızı, sürüklenebilir scrollbar vardır. Sürücüler DEVICES menüsündedir.

PATHS penceresinde modül, sample, VST, SF2 ve genel SF2 klasörleri ayrıdır. BROWSE, tıkladığın satırın kutusunu kendisi açar; seçilen klasör yanlış satıra yazılmaz.

## Kısayollar

| Tuş | İş |
| :--- | :--- |
| **SPACE** | EDIT aç/kapa, ya da durdur |
| **F1** | Yardım |
| **F2** | Hakkında |
| **F3** | Sampler |
| **F4** | Disk Op |
| **F5** | Şarkıyı çal |
| **F6** | Pattern'i çal |
| **F8 / ESC** | Durdur. Ana ekranda ESC çıkış sorar |
| **CTRL + O** | Aç |
| **CTRL + S** | Kaydet |
| **Z – M** | Alt oktav |
| **Q – U** | Üst oktav |
| **Oklar** | Satır, kanal, alan |
| **PAGE UP / DOWN** | 16 satır |
| **HOME / END** | Satır 00 / 63 |
| **DELETE / BACKSPACE** | Hücreyi temizle |
| **INSERT** | Satır ekle |

## Derleme

Yalnızca Windows API: `gdi32`, `user32`, `winmm`, `shell32`, `comdlg32`. Hazır `exe` depoya konmaz.

```cmd
cd protracker4_cpp
mkdir build
cd build
cmake .. -G "Visual Studio 15 2017"
cmake --build . --config Release
```

Çıktı: `protracker4_cpp/build/Release/ProTracker41_Native.exe`. Pencerenin adı **Protracker 4.1 Windows Edition**.

## Künye

ProTracker 4.1: Tom Beyer, Oliver Ickler, Haavard Pedersen ve Akustikrausch (Andreas Wendorf). 3.15: CryptoBurners. ProTracker: Lars Hamre ve Amiga Freelancers. Windows sürümünün portu: Hamdi Özkan.

About kutusunda bütün bu adlar durur. Tom Beyer, ProTracker 4 kaynağını bu şartla açmıştır: kaynak, çalıştırılabilirin About kutusunda bütün geliştiricilerin adları göründüğü sürece kullanılabilir.

## Lisans

Metinler depodadır. Özet onların yerine geçmez.

- ProTracker koşulları: [LICENSE](LICENSE). Serbest, ticari olmayan hobi projesidir. About'taki adlar durdukça kopyalanıp paylaşılabilir. Satılmaz. Garanti yoktur.
- 8 kanal mikseri orijinal Amiga deposunda MIT ile de sunulur: [mixer.asm](https://github.com/akustikrausch/protracker4/blob/main/src/engine/mixer.asm) ve [mix68k.asm](https://github.com/akustikrausch/protracker4/blob/main/src/engine/mix68k.asm).
- `libpt4` zlib lisansındadır: [protracker4_cpp/libpt4/LICENSE](protracker4_cpp/libpt4/LICENSE).
