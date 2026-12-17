# Protracker 4.1 Windows Edition

Bu program, ProTracker 4.1.2'nin Windows için yazılmış halidir. Arayüz C++17 ve Win32 ile oluşturulmuştur. Ses motoru orjinal `libpt4` tarafından çalınmaktadır.  Mixing 48 kHz'de yapılmaktadır ve 32 kanala kadar çıkmaktadır. SoundFont desteği, yerleşik synthesizer, VST2, VST3 ve 18 yerleşik efekt eklenmiştir.

> **Not:** Bu proje yapay zekâ desteğiyle geliştirilmiştir. Fikirler, tasarım, neyin nasıl çalışacağı ve testler bana ait; kodun büyük bir kısmı ise yapay zekâ yardımıyla yazıldı.
>
> *This project is AI-assisted. The ideas, design and testing are mine; a large part of the code was written with the help of AI.*

## Video

[![Protracker 4.1 Windows Edition](screenshots/00-video.jpg)](https://www.youtube.com/watch?v=zddEao1E-P0)

## Ekran görüntüleri

![Ana ekran, 32 kanal ve analyzer](screenshots/01-ana-ekran.jpg)

*Ana ekranda 32 kanal, kanal VU'ları ve analyzer görülmektedir.*

![Setup: 32 kanal, 48 kHz WaveOut](screenshots/02-setup.jpg)

*Setup ekranı. Miks 48 kHz'de yapılmaktadır. Çıkış WaveOut, DirectSound, WASAPI veya ASIO olarak seçilebilmektedir.*

![Disk Op ve 32 kanal osiloskop](screenshots/03-diskop.jpg)

*Disk Op'ta XM, S3M ve IT aynı listede görüntülenmektedir.*

![Sampler ve çizgi spektrum](screenshots/04-sampler.jpg)

*Sampler ve line spektrum.*

![Piyano ve 32 kanal çizgi osiloskop](screenshots/05-piyano.jpg)

*Piyano görünümünde çalan nota yeşil gösterilmektedir. Real time çaldığınızda bastığınız notaları da burada görürüsünüz.*

## İndir

Hazır buildleri [Releases](https://github.com/hamdiozkan/protracker4/releases) sayfasından indirebilirsiniz.

Geliştirme günlüğü [CHANGELOG.md](CHANGELOG.md) dosyasında bulunmaktadır. Port notları [README_PORT.md](README_PORT.md) dosyasında bulunmaktadır.

## Arayüz

Ana ekran orijinal `mainscreen_41.iff` grafiğiyle, 5×8 ve 6×8 bitmap fontla ve aynı buton yerleriyle oluşturuldu. Setup, Sampler, Disk Op, Help ve seçenek sayfaları da orijinal ILBM resimlerinden getirildi. Üste kırmızı tutamaçlı bir master volume eklendi. Bu sürgü şarkının, SoundFont'un, synth'in, VST'nin ve sample önizlemenin sesini birlikte kısmaktadır. Sağ tık ile ses %100 yapılmaktadır.

Program tam ekran açılmaktadır. Kenarlıksız tam ekran ile 1280×720 pencere arasında geçilebilmektedir. Son boyut EXE yanında `pt4_window.cfg` dosyasına yazılmaktadır.

## Otuz iki kanal

`libpt4`, ProTracker 4.1 çalarının C99 ile yazılmış halidir. Klasik 4 kanal Paula yolu, 5 ile 8 kanal arasındaki mikser ve 9 ile 32 kanal arasındaki geniş yol aynı motorda toplanmıştır. Çıkış 48 kHz stereo olarak verilmektedir. Setup ekranında OUTPUT / MODE düğmesinden Win32 WaveOut, DirectSound (DirectX), WASAPI veya kurulu bir ASIO sürücüsü (ASIO4ALL dahil) seçilebilmektedir. ASIO için ayrı bir SDK gerekmemektedir. Seçilen sürücü `pt4_audio.cfg` dosyasına yazılmakta ve sonraki açılışta hatırlanmaktadır.

Hücre notası 1 ile 120 arasında tutulmaktadır. `49` klasik C-1 olarak alınmıştır, `84` B-3 olarak alınmıştır, `61` ise sample'ın kendi hızı olarak bırakılmıştır. Klavyedeki oktav −3 ile 6 arasında tutulmaktadır. Bütün notalar 49 ile 84 arasındaysa parça klasik bir MOD gibi, birebir aynı çalınmaktadır. Bu aralığın dışına taşan notalar `.mod` kaydında oktav katlanmaktadır. Durum çubuğuna kaç notanın katlandığı yazılmaktadır.

Genişletilmiş Modül Motoru (v4.1.18): Klasik .mod dosyaları ve tracker üzerinde düzenlenip kaydedilen modüller libpt4 üzerinden çalmaya devam ederken; XM, S3M ve IT formatları aynı 48 kHz stereo çıkışa bağlı 10 oktavlık (C-0 – B-9) ve kayan nokta mikserli pt4x ses motoru ile yürütülmektedir. Bu sayede her örnek kendi orijinal c4freq (c5) örnekleme hızında, oktav kayması ve üst nota kırpılması olmadan çalınmakta; pattern ekranında orijinal notalar birebir görüntülenmektedir.

## Beş görselleştirici

Sağ üst yarı görselleştiriciye ayrılmıştır. Oraya tıklanınca şu beş mod arasında geçilmektedir:

1. **Analyzer.** 32 bant bulunmaktadır. 
2. **8 kanal osiloskop.** Klasik şeritler çizilmektedir.
3. **Çok kanal çizgi osiloskop.** 8 kanala kadar tek satır çizilmektedir. 9 ile 32 kanal arasında iki satırlık ızgara kullanılmaktadır. Her kanal kendi 48 kHz dalgasını göstermektedir.
4. **Çizgi spektrum.** Sağ alanı dolduran gölgeli bir frekans çizgisi çizilmektedir.
5. **Stereo çizgi.** Sol ve sağ kanal ayrı çizilmektedir.

Şarkı duruyorken klavyeden, piyanodan, VST'den, SoundFont'tan veya synth'ten çalınan nota da bu ekranları hareket ettirmektedir. Canlı nota yalnızca imlecin durduğu kanalın osiloskobunu ve VU'sunu oynatmaktadır. Analyzer miksin tamamını göstermeye devam etmektedir. MIDI, SF2 ve VST kanallarına da kendi osiloskop ve VU'ları eklenmiştir.

## Ekran piyanosu

Altta sekiz oktavlık bir piyano bulunmaktadır. Desen oktavları (C-1 ile B-3) ortaya yerleştirilmiştir. Altına üç oktav, üstüne C-4 ile B-6 eklenmiştir. Parça çalarken seçili sample'ın ve aktif kanalın duyurduğu tuşlar yeşil yanmaktadır. Elle basılan tuş sarı gösterilmektedir. EDIT açıksa piyano notayı aktif kanala yazmaktadır.

Piyanonun yüksekliği üst kenarından sürüklenerek 44 ile 150 piksel arasında değiştirilebilmektedir. Pattern alanı buna göre daraltılmakta veya genişletilmektedir. EDIT OPTIONS ekranına mini piyano ikonlu **PIANO: ON / OFF** anahtarı eklenmiştir. Tekerlek ile piyano kaydırılmaktadır.

**MULTI**, nota girildikten sonra kaç satır inileceğini belirlemektedir. Değeri 0 ile 32 arasında tutulmaktadır. Aşağı ok ile aynı kanalda o kadar satır inilmektedir. Sağ ok ile bir sonraki kanala geçilip yine o kadar inilmektedir. Şarkıda sonraki pattern varsa oraya geçilmektedir. Yoksa başa sarılmaktadır. Piyanodan kayıt da bu kurala uymaktadır.

## Dosya biçimleri

`.mod`, `.xmod`, `.xm`, `.s3m`, `.it` ve `.mid` dosyaları tek listeden açılmakta ve tek menüden kaydedilmektedir. Dosyanın pencereye bırakılması da yeterli olmaktadır.

- **MOD.** `M.K.` ile `32CH` arası ve 15 sample'lı modüller açılmaktadır. PT4X (32. ile 63. sample), DYN zarflar ve `81y` ile `87y` arasındaki efektler desteklenmektedir.
- **XM.** 8 ve 16 bit sample, delta, ADPCM4, ping-pong loop, volume sütunu, efekt hafızası ve `G` ile `Z` arasındaki geniş efektler okunmaktadır. C-0 ile B-7 arasındaki perde korunmaktadır. 22 kHz ve 44.1 kHz sample'lar doğru perdeye çekilmektedir. 31 slottan fazla enstrüman varsa sığacak şekilde yerleştirilmektedir. 64 satırdan uzun pattern'ler bölünmektedir.
- **S3M ve IT.** PCM, efekt harfleri, IT214 ve IT215 sıkıştırması, 8 ve 16 bit ile delta desteklenmektedir. İçeri aktarırken 64 kanala kadar okunmaktadır. Dışarı yazarken 32 kanala kadar kaydedilmektedir.
- **MIDI.** Type 0 ve Type 1 okunmaktadır. Tempo, program, banka, velocity ve 10. kanaldaki davul alınmaktadır. Parça SMF Type 1 olarak da yazılmaktadır. Genel SoundFont tanımlıysa enstrümanlar oradan alınmaktadır. Tanımlı değilse yerleşik synth kullanılmaktadır.
- **XMOD.** Bu sürümün kendi dosyasıdır. Şarkı, pattern'ler, 64 enstrümanın PCM'i, synth, SF2 ve VST atamaları ile 32 kanalın efekt zinciri tek dosyada tutulmaktadır.
- **WAV.** Kayıt 48 kHz, 16 bit ve stereo olarak yapılmaktadır. Parça bitene kadar yazılmaktadır. Parçada VST, SoundFont, synth veya efekt varsa onlar da mikse girmektedir.

MOD veya XM olarak kaydedilirken PCM'i boş olan SF2, synth ve VST enstrümanları C-2'de 8 bit sample'a çevrilmektedir.

## Enstrümanlar

Ana ekrandaki **INSTR** düğmesi 63 slotu listelemektedir. Listede ad, tür (PCM, SF2, synth veya VST) ve uzunluk bulunmaktadır. Bir slota tıklanınca o slot aktif yapılmaktadır. Çift tıklanınca SoundFont, synth veya VST penceresi açılmaktadır. Sağ tık ile ad değiştirilmektedir. Enstrüman seçimi, parametreler, kanal efekti, efekt parametreleri, slotu yeniden adlandırma ve temizleme bu ekrana toplanmıştır.

Şarkı adı, sahibi, süre, pattern sayısı ve sample sayısı ayrı bir **SONG INFO** penceresine alınmıştır. Disk Op'taki SHOW INFO ve INSTR'daki SONG INFO bu pencereyi açmaktadır.

### SoundFont 2

Program `.sf2` dosyasını açabilmektedir. Bunun için ayrı bir SoundFont kütüphanesi gerekmemektedir. Bir font seçilince ilk preset atanmakta ve panel açılmaktadır. `<` ve `>` ile preset değiştirilmektedir. Ortaya basılınca banka ve preset listesi sayfalar halinde açılmaktadır. **GENERAL SF2** değişince parçadaki bütün SF2 enstrümanları yeni fonta geçmektedir. Bank ve preset yeni fontta duruyorsa aynen korunmaktadır.

### Yerleşik synthesizer

Synth sekiz sesli olarak yapılmıştır. Yirmi parametresi ve on bir kategoride 222 hazır preset'i bulunmaktadır. 

### VST2 ve VST3

Program 64 bit derlenmektedir. 64 bit VST2 ve VST3 eklentiler programın içinde, 32 bit VST2 eklentiler ise yanındaki `pt4-pluginserver32.exe` içinde çalıştırılmaktadır. Eklenti kodu FastTracker 3'ten alınmıştır. Eklentiler PATHS penceresinde SAVE'e basınca taranmaktadır. Her dosya ayrı bir süreçte denendiği için yüklenirken çöken bir eklenti programı kapatmamaktadır. Tarama sırasında ilerleme ve sonuçlar bir pencerede gösterilmektedir.

Eklenti penceresi öndeyken nota PC klavyesinden çalınabilmektedir (32 bit eklentilerin penceresinde bu yapılamamaktadır). Kanalın çıkışı kendi osiloskobuna ve VU'suna yazılmaktadır. Enstrüman listesinde eklentinin adıyla birlikte seçili preset'in adı da gösterilmektedir.

### On sekiz efekt

Reverb, delay, chorus, flanger, phaser, distortion, bitcrusher, EQ, compressor, auto-filter ve tremolo eklenmiştir. Efekt kanala bağlanmaktadır ve WAV kaydına da girmektedir.

## Sampler

Dalga formunun üzerinde seçim desteği eklenmiştir. Yeşil dikey çizgi, loop başlangıcı ve bitişidir, sürüklenebilmektedir. Tekerlek ile iki kat yakınlaştırılmaktadır. Panele maximize, normalize, DC, boost, invert, backwards, interpol, cut, copy, paste, tunetone, upsample ve downsample konulmuştur.

## Disk Op

Ekran dört kolon ve on bir satır olarak kurulmuştur. LOAD ve SAVE satır satır durmaktadır: WAV, module, song, track, sample ve pattern. VST, SF2, synth ve FX aynı ızgaraya yerleştirilmiştir. Bu düğmelere basınca ayrı bir pencere açılmamakta, eklentiler, SoundFont'lar, synth preset'leri veya efektler dosya listesinde gösterilmektedir. VSTI ve VST FX listenin üstünde iki sekme olarak durmaktadır. SF2 dosyaları ve synth kategorileri klasör gibi açılmaktadır. Bir satıra tıklanınca seçilmekte, ikinci tıklamada veya LOAD ile atanmaktadır. Listenin tepesindeki `..` ile bir yukarı çıkılmaktadır. Sağa kırmızı, sürüklenebilir bir scrollbar konulmuştur. Sürücüler DEVICES menüsüne alınmıştır.

PATHS penceresinde modül, sample, VST, SF2 ve genel SF2 klasörleri ayrı tutulmaktadır. 

## Kısayollar

| Tuş | İş |
| :--- | :--- |
| **SPACE** | EDIT modunu açmaktadır veya kapatmaktadır. Çalma sırasında durdurmaktadır. |
| **F1** | Yardımı açmaktadır. |
| **F2** | Hakkında penceresini açmaktadır. |
| **F3** | Sampler'ı açmaktadır. |
| **F4** | Disk Op'u açmaktadır. |
| **F5** | Şarkıyı çalmaktadır. |
| **F6** | Pattern'i çalmaktadır. |
| **F8 / ESC** | Çalmayı durdurmaktadır. Ana ekranda ESC çıkışı sormaktadır. |
| **CTRL + O** | Dosya açmaktadır. |
| **CTRL + S** | Kaydetmektedir. |
| **Z – M** | Alt oktavı çalmaktadır. |
| **Q – U** | Üst oktavı çalmaktadır. |
| **Oklar** | Satır, kanal ve alan arasında gezmektedir. |
| **TAB / SHIFT + TAB** | Sonraki veya önceki track'e geçmektedir. |
| **CTRL + YUKARI / AŞAĞI** | Klavyenin çaldığı oktavı bir yukarı veya aşağı kaydırmaktadır. Durum çubuğundaki oktav göstergesine sol veya sağ tıklamak da aynı işi yapmaktadır. |
| **PAGE UP / DOWN** | 16 satır atlamaktadır. |
| **HOME / END** | Satır 00'a veya 63'e gitmektedir. |
| **DELETE / BACKSPACE** | Hücreyi temizlemektedir. |
| **INSERT** | Satır eklemektedir. |

## Derleme

Program yalnızca Windows API ile derlenmektedir: `gdi32`, `user32`, `winmm`, `shell32`, `comdlg32`, `ole32` ve `advapi32`. DirectSound çalışma anında yüklenmektedir. Derlemek için:

```cmd
cd protracker4_cpp
cmake -S . -B build_vs64 -G "Visual Studio 15 2017" -A x64
cmake --build build_vs64 --config Release
```

Çıktı `protracker4_cpp/build_vs64/Release/ProTracker41_Native.exe` dosyası olmaktadır. 32 bit eklentiler için `pt4-pluginserver32.exe` gerekmektedir. Kaynağı `protracker4_cpp/pluginserver/` içindedir ve 32 bit MinGW ile derlenmektedir:

```cmd
g++ -std=c++20 -O2 -mwindows -I protracker4_cpp protracker4_cpp/pluginserver/pt4_pluginserver32.cpp -static -Wl,--large-address-aware -o pt4-pluginserver32.exe
```

Bu dosya `ProTracker41_Native.exe` ile aynı klasörde durmalıdır.

## Künye

ProTracker 4.1, Tom Beyer, Oliver Ickler, Haavard Pedersen ve Akustikrausch (Andreas Wendorf) tarafından yazılmıştır. 3.15 sürümü CryptoBurners'a aittir. ProTracker, Lars Hamre ve Amiga Freelancers tarafından yazılmıştır. Windows sürümüne Hamdi Özkan tarafından port edilmiştir.

Bu adların hepsi About kutusunda durmaktadır. Tom Beyer, ProTracker 4 kaynağını şu şartla açmıştır: kaynak, programın About kutusunda bütün geliştiricilerin adları göründüğü sürece kullanılabilmektedir.

## Lisans

Lisans metinleri depoya konulmuştur. Buradaki özet onların yerine geçmemektedir.

- ProTracker koşulları [LICENSE](LICENSE) dosyasında bulunmaktadır. Serbest, ticari olmayan bir hobi projesi olarak bırakılmıştır. About kutusundaki adlar durduğu sürece kopyalanıp paylaşılabilmektedir. Satılmamaktadır. Garanti verilmemektedir.
- 8 kanal mikseri orijinal Amiga deposunda MIT lisansı ile de sunulmuştur: [mixer.asm](https://github.com/akustikrausch/protracker4/blob/main/src/engine/mixer.asm) ve [mix68k.asm](https://github.com/akustikrausch/protracker4/blob/main/src/engine/mix68k.asm).
- `libpt4` zlib lisansı ile yayınlanmıştır: [protracker4_cpp/libpt4/LICENSE](protracker4_cpp/libpt4/LICENSE).
