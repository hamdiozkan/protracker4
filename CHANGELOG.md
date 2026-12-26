# ProTracker 4.1 Native — Geliştirme Tarihçesi (CHANGELOG)

Bu dosya, **ProTracker 4.1 Windows Edition** (Windows x64 / x86) projesinin geliştirme aşamalarını kronolojik tutar.

---

## [4.1.20] — 2026-12-26 — BPM ve Tempo Düzeltmeleri, 64 Satırdan Uzun Pattern'ler

### BPM ve speed (`pt4_ui.*`, `pt4_audio.*`, `libpt4`)
- SPD ve BPM düğmeleri çalarken sadece ekrandaki sayıyı değiştiriyordu, parçaya bir etkisi yoktu. Artık basınca tempo hemen değişiyor. Durum çubuğunda da Setup'ta da böyle, bütün formatlarda çalışıyor.
- Parça `Fxx`, `Axx` ya da `Txx` ile tempoyu değiştirince SPD/BPM alanı eski değerde kalıyordu. Çalarken artık o anki değerler görünüyor, durunca çalmadan önceki değerler geri geliyor.
- MOD baştan çalınırken ekranda ne yazarsa yazsın 125 BPM ve speed 6 ile başlıyordu. Artık ekrandaki değerlerle başlıyor. CONTINUE da durduğu tempoyla devam ediyor.
- Setup'taki TIMING CIA/VBL ayarı MOD'larda artık gerçekten çalışıyor. VBL'de her `Fxx` speed sayılıyor, tempo 125 BPM'de sabit kalıyor.

### XM / S3M / IT (`pt4_xmixer.*`, `pt4_xsong.cpp`)
- Impulse Tracker'ın `T0x` ve `T1x` tempo kaydırma komutları yüklenirken atılıyordu, artık çalışıyor. `T00` son kaydırmayı tekrarlıyor. Scream Tracker 3'te bu komutlar olmadığı için S3M'de eskisi gibi yok sayılıyor.
- Tempo değişikliği ses tamponu bitene kadar gecikiyordu, artık bulunduğu tick'ten itibaren geçerli.
- IT dosyası XM olarak kaydedilirken `T0x` / `T1x` yanlışlıkla speed komutuna dönüşüyordu. Artık yazılmıyor.

### 64 satırdan uzun pattern'ler (`pt4_tracker.*`, `pt4_ui.cpp`)
- XM ve IT'de pattern 64 satırdan uzunsa müzik devam ederken çalma barı 63. satırda takılıp kalıyordu. Uzun pattern'ler artık 64 satırlık sayfalar hâlinde gösteriliyor, bar 63'ü geçince sonraki sayfa geliyor. Satır numaraları gerçek satırı gösteriyor (64, 65 … 127 gibi).
- CONTINUE 63'ten sonraki bir satırda durulduysa oradan devam ediyor. İmleçten ve pattern çalarken de ekrandaki sayfanın gerçek satırından başlanıyor.
- XM ve IT'de pattern çalarken ekran ilk order'a atlıyordu, düzeldi.
- Sayfalar şimdilik yalnızca çalarken değişiyor, dururken imleçle sonraki sayfaya geçilemiyor.

---

## [4.1.19] — 2026-12-17 — Playlist Düzeltmeleri, 64-bit Derleme, 32-bit VST ve VST3, DirectSound/WASAPI/ASIO, Disk Op Listeleri

### Playlist (`pt4_tracker.cpp`, `pt4_audio.*`, `pt4_xmixer.cpp`)
- Playlist'te XM, S3M veya IT'den sonra MOD gelince ekranda yeni parçanın pattern'leri görünürken bir önceki parça çalmaya devam ediyordu. MOD yüklenirken eski XM/S3M/IT mikseri artık bırakılıyor.
- Parçanın sonundaki geri `Bxx` atlaması (ELYSIUM.MOD'daki `B09` gibi) bazen parçayı bitirmek yerine baştan döndürüyordu. Özellikle POS ile ileri sarılınca oluyordu. Çalınan order'lar artık ses tarafında ayrıca tutuluyor; ileri sarınca o noktaya kadarki order'lar da çalınmış sayılıyor. Parça bitince sıradakine, REPEAT'te listenin başına geçiliyor.

### S3M / IT efektleri (`pt4_xsong.cpp`)
- S3M ve IT'de order listesindeki `+++` ve `---` işaretleri ayıklanırken `Bxx` eski numarayla kalıyordu, atlamalar yanlış order'a gidiyordu. `Bxx` değerleri artık yeni sıraya çevriliyor.
- IT'de `Cxx` onaltılık okunuyor (`C10` = satır 16). S3M'de eskisi gibi onluk.

### 64-bit derleme ve VST (`pt4_plughost.*`, `pt4_plugbridge.h`, `pt4_vst.*`, `pluginserver/`)
- Windows sürümü artık 64-bit derleniyor. 32-bit exe 64-bit eklentileri yükleyemediği için listede neredeyse hiçbir şey görünmüyordu.
- Eklenti tarafı FastTracker 3'teki kodla değiştirildi:
  - 32-bit VST2 eklentiler (Nexus vb.) `pt4-pluginserver32.exe` içinde çalışıyor; ses ve MIDI paylaşılan bellekle gidip geliyor.
  - VST3 desteği eklendi.
  - Her eklenti taranırken ayrı bir süreçte deneniyor; yüklenirken çöken bir eklenti programı düşürmüyor.
- PATHS'te SAVE'e basınca açılan tarama penceresine ilerleme çubuğu, denenen dosya ve sonuç listesi kondu.
- Bazı VST3'lerde PARAMS açılınca program kilitleniyordu. Eklentiler artık ana thread'de yükleniyor.
- Enstrüman listesinde VSTi'nin yanında seçili preset'in adı da yazıyor (`Pianoteq 9: Steinway D` gibi). Eklentinin kendi penceresinden seçilen preset de görünüyor. Roland Cloud gibi preset adı vermeyen eklentilerde ton adı eklentinin kayıtlı durumundan okunuyor. Sığmayan adlar kayarak gösteriliyor.

### Ses çıkışı (`pt4_audio.*`, `pt4_setup.cpp`, `pt4_ui.cpp`)
- WaveOut'un yanına DirectSound (DirectX), WASAPI ve ASIO çıkışları eklendi. Setup'ta OUTPUT / MODE'a basınca sürücü menüsü açılıyor.
- ASIO için Steinberg SDK gerekmiyor. Kurulu sürücüler kayıt defterinden okunuyor; ASIO4ALL ve ses kartlarının kendi 64-bit ASIO sürücüleri listede çıkıyor. Sürücü destekliyorsa 48 kHz'e alınıyor.
- Seçilen sürücü `pt4_audio.cfg`'ye yazılıyor, program bir sonraki açılışta aynı sürücüyle başlıyor. Setup ekranında o an kullanılan çıkışın adı görünüyor.

### Disk Op (`pt4_ui.cpp`)
- VSTI/VSTFX, SF2, BUILT-IN SYNTH ve BUILT-IN FX düğmeleri artık ayrı pencere açmıyor, içerikleri dosya listesinde çıkıyor. VSTI ve VST FX listenin üstünde iki sekme. SF2 dosyaları ve synth kategorileri klasör gibi açılıyor, `<< BACK` ile geri dönülüyor. Tıklayınca seçiliyor, tekrar tıklayınca ya da LOAD ile atanıyor; atanmış olan `*` ile işaretli.

### Klavye ve oktav (`pt4_ui.cpp`)
- TAB bir sonraki track'e, SHIFT+TAB bir öncekine geçiyor.
- Klavyenin çaldığı oktav durum çubuğundaki göstergeden değiştirilebiliyor: sol tık yukarı, sağ tık aşağı, tekerlek de çalışıyor. Klavyeden CTRL+YUKARI / CTRL+AŞAĞI. Numpad `*` ve `/` duruyor.

### Derleme
- CMake ayarı 64-bit (`-A x64`) derlemeye göre güncellendi. Derleme sonunda `pt4-pluginserver32.exe` exe'nin yanına kopyalanıyor.
- `ABOUT` ekranındaki sürüm 4.1.19 yapıldı.

---

## [4.1.18] — 2026-12-10 — Mini Player, 10-Band EQ, Ortak Playlist, Radio ve XM/S3M/IT Ses Motoru Güncellemeleri

### Mini Player Modu, 10-Band Stereo Equalizer ve Ortak Playlist (`pt4_ui.*`, `pt4_audio.*`)
- Sağ üst köşedeki tam ekran butonunun soluna **PLAYER** geçiş düğmesi eklendi; etkinleştirildiğinde uygulama kompakt Winamp tarzı Mini Player görünümüne (`420x230`, `1.25x` ölçekte `525x288`) geçirildi ve orta bölümde tıklanabilir osilatör/spektrum ekranı korundu.
- Uygulama kapatılırken pencerenin ekran konumu ve son görünüm modu (`Tracker` veya `Player`) `pt4_window.cfg` dosyasına kaydedildi; bir sonraki açılışta aynı mod ve konumdan devam edildi.
- Player görünümüne yandan açılır **10-band stereo Equalizer** (`60 Hz – 16 kHz`, `-12..+12 dB`, preamp ve gerçek zamanlı biquad filtreleme) ve yandan açılır **Playlist editörü** eklendi.
- Ana ekrandaki `HELP` ve `EXIT` butonlarının altına **PLAYLIST** ve **RADIO** butonları yerleştirildi; `DATE`, `TIME`, `PLAY` sayaçları alt çizgiye hizalandı.
- Sol tarafta açılan Playlist paneli ile diskten sıralı parça ekleme, `SEQ / REPEAT / RANDOM` çalma kipleri ve `ON/OFF` kontrolü sağlandı. Playlist listesi ve aktif parça durumu **Tracker modu ile Player modu arasında ortak** tutuldu; modlar arası geçişte liste ve çalma sırası korundu.

### Radio Özelliği ve Seçenekler (`pt4_ui.cpp`, `pt4_optpages.cpp`)
- **RADIO** modu açıldığında ModArchive ve Modland arşivlerinden karma olarak rastgele `.mod`, `.xm`, `.s3m` veya `.it` modülü indirilip doğrudan çalındı.
- `EDIT OPTIONS` 7. sayfaya **RADIO SETUP** başlığı ve **SAVE DOWNLOADED SONGS** anahtarı eklendi; seçenek açıldığında indirilen modüller program yanındaki `RADIO` klasörüne kaydedildi.

### XM, S3M ve IT Ses Motoru İyileştirmeleri (`pt4_xsong.*`, `pt4_xmixer.*`, `pt4_tracker.*`, `pt4_formats.cpp`, `pt4_modformats.cpp`)
- Klasik `.mod` dosyaları için `libpt4` motoru olduğu gibi korunurken, `XM`, `S3M` ve `IT` formatları için 10 oktavlık (`C-0..B-9`) ve kayan nokta mikserli yeni ses/yükleme motoru (`pt4x`) entegre edildi.
- **IT (Impulse Tracker) Düzeltmeleri:** Her örnek için `c4freq` (`c5 / 2.0`) örnekleme frekansı doğrudan oynatıcıya taşındı; yüksek `c5` değerli örneklerde (`14.8 kHz`, `44.1 kHz`, `53 kHz`) görülen oktav düşmesi ve üst nota kırpılması giderildi, pattern ekranında orijinal IT notaları (`E-4`, `G-5`, `B-5`, `E-6` vb.) birebir gösterildi.
- IT214 ve IT215 sıkıştırmalı (`width 9/17` bit geçişleri, delta-of-delta) 8-bit/16-bit ve stereo örnekler, `IMPI` enstrüman/zarf tabloları, ping-pong döngüler, `254/255` sıra işaretleri, `Mxx`, `Vxx`, `Wxy`, `Uxy`, `Sxx`, `Xxx` efektleri ve volume sütunu panning (`128..192`) işleyişi düzeltildi.
- **XM & S3M İyileştirmeleri:** Çoklu örnek eşlemeli XM enstrümanları, volume/panning zarfları, `ADPCM4` sıkıştırmalı örnekler, S3M `SCRM` efekt eşlemeleri, lineer/Amiga frekans kaydırma eğrileri ve kanal bazlı VU/osiloskop aktarımı kararlı hâle getirildi.

### Çalma Akışı, Yumuşak Durdurma (`Soft Stop`) ve Arayüz (`pt4_audio.cpp`, `pt4_ui.cpp`)
- `STOP` tuşuna basıldığında tüm kanalların aniden kesilmesi yerine doğal akışında (~1.8 sn) sönümlenerek durması sağlandı; osiloskop ve spektrum çubukları sesle eşzamanlı olarak sıfıra indirildi ve durma sonundaki pik artığı temizlendi.
- Çalma sırasında `POS` rakamlarına yukarı/aşağı tıklayarak ileri-geri sarma, durdurulduğu noktadan `PLAY` ile devam etme, parça bitiminde başa sarma ve açılışta boş pattern ile başlama eklendi.
- `PLST` penceresi sadeleştirilip Windows klasör seçici (`Browse` / `Add Path`) ile bağlandı; uzantısız Amiga sample dosyaları başlık bilgisinden otomatik tanındı.
- `ABOUT` ekranına sürüm numarası (`VER: 4.1.18`) ve derleme tarihi/saati eklendi; `HAMDI OZKAN` imzası diğer geliştirici adlarıyla aynı gölge stiline hizalandı.

---

## [4.1.17] — 2026-12-08 — VSTi/VSTfx Preset Düzeltmeleri, Format & Replay İyileştirmeleri

### VSTi / VSTfx Preset ve Durum Yönetimi (`pt4_vst.*`, `pt4_ui.cpp`)
- `flagChunks` kullanan VSTi eklentilerinde (Full Bucket serisi vb.) seçilen aktif preset'in çalma sırasında 0. preset'e dönmesi sorunu giderildi (`PT4K`: hem bank chunk `effGetChunk(0)` hem aktif preset chunk `effGetChunk(1)` birlikte alınıp geri yükleniyor).
- Chunk kullanmayan (`!flagChunks`) VST2 eklentileri için program numarası (`effGetProgram` / `effSetProgram`) ve tüm parametre değerleri (`PT4P`) yakalanıp kaydedilecek şekilde güncellendi.
- Çalma başlatılırken (`startPlayback`) ve VST editör penceresi kapatıldığında (`takeEditorClosed`) aktif preset ve parametrelerin tüm kanallara anında aktarılması sağlandı.
- Tarama sırasında `effStartProcess` çağrılmamış eklentilerde `effStopProcess` çağrılmasından kaynaklanan olası çökmeler engellendi ve `hostCallback` null kontrolleri eklendi.

### Sample, Modül Formatları ve Ses Motoru (`pt4_ui.cpp`, `pt4_formats.cpp`, `pt4_modformats.cpp`, `libpt4`)
- IFF (`8SVX` sıkıştırmasız / Fibonacci Delta / Exponential Delta, `16SV`, stereo `CHAN` ve çok oktav), WAV (8/16/24/32-bit PCM, 32-bit float, `smpl` loop), AIFF/AIFC ve ham RAW/SMP sample yükleme desteği düzeltildi.
- `libpt4` replay, voice ve `.mod`/`.xmod` format yükleme/kaydetme akışlarında iyileştirmeler yapıldı.
- `ABOUT` ekranına build numarası, derleme tarihi ve saati eklendi.

---

## [4.1.15] — 2026-11-28 — Piyano Toggle İkonu ve PATHS Browse Düzeltmesi

### MULTI adım ayarı (`pt4_tracker.*`, `pt4_optpages.*`, `pt4_opttables.h`)
- Sayfa 1'de işlevsiz olan "MULTI 1 2 3 4" kaldırıldı; yerine 0..32 arası **MULTI sayısı** ve kutunun sağ ucunda yukarı/aşağı ok düğmeleri (basılı tutunca otomatik tekrar, sayıya tıklayınca elle giriş) geldi.
- **MULTI her zaman "kaç satır aşağı inileceği"dir.** Nota girişinden sonra: **DOWN** = aynı track'te MULTI satır aşağı; **RIGHT** = bir sağdaki track'e geç ve MULTI satır aşağı in. Son satır / son track aşılınca şarkıda sonraki pattern varsa oraya geçer, şarkı sonunda / tek pattern'de aynı pattern'de başa sarar. MULTI 0 ise DOWN eski adımı (QUANTIZE / 1 satır) kullanır, RIGHT sadece sağa geçer. Piyanodan kayıt da aynı kuralı kullanır.

### Seçenekler Sayfa 1 — Piyano Toggle (`pt4_optpages.cpp/.h`, `pt4_ui.cpp`)
- 1 nolu pencerede (EDIT OPTIONS) 7. satırdaki boş hücre (x = 360..474, y = 110..120) mini piyano ikonlu **PIANO: ON / OFF** toggle düğmesine dönüştürüldü.

### PATHS diyalogu BROWSE düzeltmesi (`pt4_ui.cpp`)
- PATHS penceresindeki her **BROWSE** düğmesi tıklanınca kendi satırının metin kutusunu (`m_pathsEditField`) otomatik aktifleştirir; böylece seçilen klasör her zaman doğru alana (MOD / SMP / VST / SF2 / General SF2) yazılır.

---

## [4.1.14] — 2026-11-28 — INSTR Ekranı, Şarkı Bilgisi Modalı, Piyano İyileştirmeleri, Flicker Düzeltmesi

### Ekran titremesi (flicker)
- `PT4Graphics::present` artık kareyi önce bellek DC'sinde (off-screen) hazırlayıp pencereye tek `BitBlt` ile basıyor; yüksek çözünürlüklerde `StretchDIBits`in yarım karelerinden doğan, buton aralarındaki yanıp sönen alanlar giderildi.

### INFO -> INSTR (`pt4_ui.cpp`)
- Ana ekrandaki **INFO** düğmesi **INSTR** oldu. Açılan ekranda 63 enstrüman slotunun **adları** (sample adı, yoksa SF2 / Synth / VSTi adı) + tür (PCM / SF2 / SYN / VST) + uzunluk listelenir; kırmızı scrollbar sürüklenebilir.
- Slota **tıkla = aktif sample** (ana ekranın solundaki SAMPLE no / FILE adı eşzamanlı değişir). **Çift tık = SF2 / Synth / VSTi penceresi**, sağ tık = adı değiştir.
- FX ile ilgili düğmeler buraya taşındı: INSTRUMENT (SF2/VSTI), INSTRUMENT PARAMS, FX (TRACK), FX PARAMS, RENAME SLOT, CLEAR INSTRUMENT, CLEAR TRACK FX. Seçenekler sayfa 7'deki VSTI / FX düğmeleri kaldırıldı.
- Eski INFO bilgileri (şarkı adı, sahibi, süre, pattern, sample / plugin sayısı, bayt toplamları, POS/PAT/LEN) ayrı bir **SONG INFO modalına** alındı; DISK OP'taki **SHOW INFO / HIDE INFO** düğmesine ve INSTR ekranındaki SONG INFO düğmesine bağlı (eski gizli dosya gizleme anahtarı kaldırıldı).

### Piyano
- **Canlı nota göstergesi**: piyanodan / klavyeden çalınan nota artık tüm kanalların osiloskop / VU'sunu değil, yalnızca **cursor'ın bulunduğu track'in** osiloskop ve VU çubuğunu oynatır (`PT4Audio::setLiveChannel`). Analyzer genel miksi göstermeye devam eder.
- **EDIT modu**: piyanodan fareyle basılan notalar PC klavyesinde olduğu gibi aktif track'e yazılır.
- **Piyano yüksekliği** (üst kenardaki tutamaç şeridini fareyle sürükleyerek 44..150 px); pattern alanı buna göre otomatik küçülür / büyür.

---

## [4.1.13] — 2026-11-28 — DISK OP Refactor, Master Volume Slider, MIDI Osiloskoplari

### MIDI / SF2 / Synth / VSTi kanallarında osiloskop ve VU
- `PT4Vst::render` her kanalın (track) eklenti çıkışını 4:1 filtreleyip kanal başına scope tamponuna yazar (`trackScope`); `PT4Audio::fillBuffer` bunu libpt4 scope'una ve kanal seviyesine ekler. Artık MIDI çalarken tüm kanal osiloskopları / çizgi osiloskopları / VU çubukları çalışır (önceden libpt4'ün boş sample'ları yüzünden sessizdi). Analyzer ve spektrum zaten nihai miks'ten çalışıyordu.

### DISK OP ekranı yeniden düzenlendi (`pt4_ui.cpp`)
- Sol panel 4 kolon x 11 satırlık yeni düğme ızgarası: **LOAD** (WAV / MODULE / SONG / TRACK / SAMPLE / PATTERN satırlarında LOAD + SAVE), **LOAD VSTI / SF2 / SYNTH / FX / VST FX** (seçili dosya .dll / .sf2 ise doğrudan, değilse menü; sağ tık = kaldır), MODS / SMPS / HOME / DEVICES kısayolları, PATH / FREE / FILE / MASK.
- Gereksiz PACKING (PP20) ve MODFORM (IFF) düğmeleri, "NOT AVAILABLE ON PC" hücreleri ve 16 sürücü hücresi kaldırıldı (sürücüler DEVICES menüsünde).
- Listenin en üstünde **`..`** satırı: çift tık (veya sağ tık) = PARENT; gezinirken geldiğimiz klasör seçili kalır.
- Liste sağında klasik Amiga **kırmızı dikey scrollbar** (sürüklenebilir tutamaç).

### Master volume slider
- Üst panelde (x 307..318, y 1..43) kırmızı Amiga tutamaçlı dikey slider: sürükle = genel ses, sağ tık = %100. Ses artık nihai miks'e (şarkı + SF2/Synth/VSTi + sample önizleme) uygulanır.
- Fare tekerleği piyanoyu kaydırır.

---

## [4.1.12] — 2026-11-27 — 120 Notalık Hücre Modeli, Tek Merkezli Nota↔Periyot, S3M ve IT Uyumluluğu

### Nota modeli (`pt4_types.h/.cpp`, `pt4_tracker.cpp`)
- **Hücre notası artık 1..120** ve IT / MIDI ölçeğinde (`nota = MIDI + 1`): `49 = C-1` (periyot 856) … `84 = B-3` (113) klasik 3 oktav; `61 = C-2` sample'ın kendi hızı (XM C-4, IT C-5, S3M C-4); `1` = C-1'in 4 oktav altı, `120` = B-6. Oktav numaraları −3..6; adlar `c-1`, `c#2`... (C-0'ın altı küçük harf).
- **Tek yerde nota↔periyot**: `pt4_note_to_period`, `pt4_period_to_note`, `pt4_period_to_note_ext`, `pt4_note_fold`, `pt4_build_note_names` (diyez/bemol).
- **XM "oktav bandı" hack'i ve `PT4Sample.noteOffset` kaldırıldı.** Her XM/S3M/IT sample'ı tek slot; nota = XM `k+12`; sample'ın `relNote`, finetune ve C5Speed'i tam yarım ton kaymaya (nota kaydırma) + 1/8 yarım ton finetune'a dönüşür (PAL düzeltmesi dahil). 131070 baytı aşan sample küçültülür ve perde telafi edilir. 63 sample slotu (PT4X bloğu).
- **Motor (`libpt4`) "xnote" kipi** (yalnızca çalma, host uzantısı): nota numaraları `PTXN` alt bilgisiyle taşınır; kanal periyodu 1/4 Paula birimi, kayma/vibrato/arpej/glissando buna göre ölçeklenir. Tüm notaları 49..84 içinde olan şarkılar klasik MOD olarak (bit-bit aynı) çalınır. Test: 22 MOD'dan 19'u eski yola göre özdeş (kalan 3: DYN/15 sample/kesik dosya, önceden de aynı); perde testi n=1..120 → ±4 cent (en yüksek 3 nota ±15 cent, periyot çözünürlüğü).
- **`.mod` kaydı**: 49..84 dışı notalar oktav katlanarak klasik aralığa alınır ve durum çubuğunda sayısı bildirilir; 32..63. sample'lar `PT4X` bloğuyla kaydedilir/okunur.
- **VSTi**: `pt4_event.note` eklendi, MIDI notası = `nota − 1` (eski perde türetmesi kaldırıldı).
- **Klavye / piyano**: PC tuşları oktavı −3..6; ekran piyanosu notaları 13..108 (XM C-0..B-7 tam) gösterir.
- `.xmod` sürüm 2 (yeni nota ölçeği; sürüm 1 okunurken +48 eklenir, `NOFS` bölümü kaldırıldı).

### S3M ve IT (`pt4_modformats.cpp`, yeni)
- **İçe aktarma**: `.s3m` (PCM, BCD pattern break, tüm efekt harfleri → MOD efektleri, efekt belleği, ince/ekstra ince kaydırmalar, `S` alt komutları, `V` genel ses), `.it` (örnek ve enstrüman kipi, nota→sample tablosu, IT214/IT215 sıkıştırmalı sample'lar, 8/16 bit, delta, ping-pong, değişken satır sayısı, ses sütunu, 64 kanal → ≤32). Varsayılan panning ilk notada `8xx` ile eklenir.
- **Dışa aktarma**: `.s3m` ve `.it` (sample kipli). Disk menüsü, dosya süzgeçleri, Windows dosya iletişim kutusu, komut satırı ve `--script load` güncellendi.
- Gerçek dosyalarla yükleme/çalma testi: `aryx.s3m`, `K_WANDER.S3M`, `SPRING.S3M`, `ash_technodancer.it`, `Touch the Sky.it` + 5 XM. Sentetik gidiş-dönüş testi (S3M/IT/XM/XMOD/MOD): nota, sample, efekt ve PCM verisi birebir.

---

## [4.1.11] — 2026-11-27 — Piyano Klavyesi: Çalarken Tuş Gösterimi ve 8 Oktav

- **Çalma sırasında tuş vurgusu** (`pt4_ui.cpp`, `collectPlayingKeys`): Parça çalarken ekran piyanosunda, seçili sample'ın (herhangi bir track'te) ve aktif track'in (imleç kanalı) o an duyulan notaları yeşil renkte basılı görünür. Nota, aynı kanalda sonraki nota / `C00` kesmesi gelene kadar; PCM sample'larda ayrıca kanal seviyesi sıfırlanana (sample bitene) kadar basılı kalır. Canlı çalınan tuşlar yine sarıdır.
- **8 oktav (96 tuş)**: Piyano 6 oktavdan 8 oktava çıkarıldı. Desen oktavları (C-1..B-3) ortada, altında 3 oktav (`C<2`, `C<1`, `C-0`), üstünde `C-4..B-6`. Tuş genişliği 30→22 px (1280 px ekrana sığar). Gri tuşlar hâlâ "desene kaydedilemeyen" aralıktır.
- **Gerçek perde gösterimi**: `PT4Sample.noteOffset` (yarım ton) eklendi; XM içe aktarırken oktav bandının kaymasından hesaplanır (`gerçek nota = hücre notası + noteOffset`). Piyano XM'in gerçek C-0..B-7 perdesini gösterir. `.xmod` dosyasına isteğe bağlı `NOFS` bölümüyle kaydedilir (eski okuyucular yok sayar); `.mod`/`.xm` dışa aktarımında tutulmaz. Yeni sample yüklenince / MOD2SAMPLE yapılınca sıfırlanır.
- **Geliştirici test harness'ı** (`main.cpp --script`): `load` artık `.xm` / `.xmod` dosyalarını da açar; `sleep`, `sample`, `channel` komutları eklendi.

---

## [4.1.10] — 2026-11-27 — XM Oktav Aralığı (C-0..B-7) Doğru Perde, Proje Yolu Temizliği

### XM'de 3 oktav sınırının aşılması (`pt4_formats.cpp`)
- **Tespit**: Tracker hücresi yalnızca `1..36` (C-1..B-3, 3 oktav) not tutabiliyor; XM ise 96 nota (C-0..B-7, 8 oktav). Eski içe aktarma sınır dışı notaları oktav katlayarak (`n±12`) yerleştiriyordu; `Congo Nights.xm` gibi dosyalarda düşük oktavlı notalar 1-3 oktav yanlış perdede çalıyordu. XM motoru zaten `NOTES EXT` periyotlarını destekliyor ancak hücre modeli bunları taşıyamıyor.
- **Çözüm — oktav bantları**: Her XM sample'ı kullanılan nota aralığına göre 3 oktavlık "bantlara" bölünür. Bant, sample'ın `2^(W/12)` oranında yeniden örneklenmiş kopyasıdır: düşük notalar için yukarı örneklenmiş (kübik interpolasyon), yüksek notalar için aşağı örneklenmiş (alan ortalamalı, aliasing yok) kopya. Böylece C-0'dan B-7'ye her notanın perdesi birebir korunur. Yukarı örnekleme 131070 bayt sınırını aşmayacak şekilde sınırlandırılır.
- **Bant seçimi**: Her notanın slotu, kullanılan en yakın bant ile (nota + enstrüman + keymap) belirlenir; slot yetersizse (31) en az kullanılan bantlar elenir.
- **Pencere dışına çıkan glide'lar**: Hedef notası çalan sample'ın penceresinin dışında kalan `3xx/5xy/Fx` kaymaları, hedef notanın kendi bandından yeniden tetiklenir (perde doğru, kayma kaldırılır).
- **PAL/NTSC düzeltmesi**: XM C-4 = 8363 Hz, Amiga PAL C-2 = 8287 Hz (-16 cent); her sample'a +1 finetune adımı eklendi.
- **Doğrulama**: C-0..C-7 sentetik sinüs testi (8 nota) — hepsi doğru oktavda (oran 0.991 → PAL farkı düzeltilmeden önceki değer). 5 gerçek XM dosyasında hatalı oktav katlanması: `Congo Nights` 436→0, `2 Hard 2 Think` 639→0, `303rd Dimension` 20 nota (34 bant > 31 slot), diğerleri 0.
- `PT4_XM_DEBUG=1` ortam değişkeni ile içe aktarma özeti stderr'e yazdırılabilir.

### Derleme / proje yolu
- `CMakeLists.txt`: MinGW `windres` aracı boşluk içeren `-I` yollarında çöktüğü için (yol: `Protracker 4.1`) RC derleme kuralından include dizinleri çıkarıldı (`pt4_resource.rc` yalnızca yanındaki `pt4_icon.ico`'yu kullanır).

---

## [4.1.9] — 2026-11-27 — XM Oynatma, Ses Seviyesi, Enstrüman Doğruluğu ve FX İcra Düzeltmeleri

### XM Ses Seviyesi ve Stereo Panning (`libpt4/src/voice.c`, `replay.c`, `pt4_internal.h`)
- **Çoklu Kanal Ses Seviyesi Düzeltmesi**: `libpt4/src/voice.c` içinde 4'ten fazla kanallı wide/XM dosyalarında `L * 4 / 32` (-18 dB) ölçeklemesi kaldırıldı; gerçek kanal sayısına (`s->nch`) göre algısal karekök kazanç tablosu + yumuşak soft-knee limiter eklendi (XM parçaları +10 ile +18 dB daha güçlü, clipping olmadan çalar).
- **Gerçek Stereo Panning (`8xx` & `E8x`)**: `libpt4` motoruna kanal bazlı `pan[32]` desteği eklendi; XM `8xx` ve `E8x` panning komutları artık yok sayılmıyor, gerçek zamanlı stereo miksere uygulanıyor.

### XM Enstrüman & Sample Doğruluğu (`pt4_formats.cpp`)
- **Relative Note (`relNote`) + Otomatik Yeniden Örnekleme**: 22 kHz / 44.1 kHz gibi yüksek `relNote` veya 131070 bayt üzeri XM sample'ları doğrusal enterpolasyonla doğru perdeye/uzunluğa ölçeklenir (`finetune` dahil).
- **Çoklu Sample Enstrümanlar (`keymap[96]`) ve >31 Enstrüman Sıkıştırma**: `keymap[96]` üzerinden `(enstrüman, alt-sample)` çiftleri analiz edilip 31 ProTracker slotuna akıllıca eşlenir; 32–128 arası enstrümanlar artık bozulup kaymaz.
- **ADPCM4 (`0xAD`) Sıkıştırma, Ping-Pong Loop ve 16-bit Yuvarlama**: OpenMPT/ModPlug ADPCM4 sample'ları çözülür, ping-pong (çift yönlü) loop'lar ileri loop'a açılır, 0 uzunluklu loop'ların vızıltı yapması engellenir.
- **Değişken Pattern Uzunluğu**: 64 satırdan kısa XM pattern'lerinin son satırına `D00` eklenir; 64 satırdan uzun (ör. 80, 128 satır) pattern'ler otomatik olarak 64 satırlık parçalara bölünür ve `Bxx` sıçramaları güncellenir.

### XM Efekt Hafızası, Volume Sütunu ve Genişletilmiş Efektler
- **XM Efekt Hafızası**: Kanal bazlı hafıza ile `100`, `200`, `A00`, `500`, `600`, `E10`, `E20`, `EA0`, `EB0`, `900`, `R00` komutları artık önceki sıfır-dışı parametreyi koruyup doğru icra eder.
- **Tam Volume Sütunu (`0x10..0xFF`)**: Set Volume, Vol Slide Up/Down (3xx/4xx ile birleşerek 5xy/6xy olur), Fine Vol Up/Down (`EAx`/`EBx`), Vibrato Speed/Depth (`4xy`), Panning (`8xx`) ve Tone Portamento (`3xx`).
- **Genişletilmiş XM Efektleri (`G..Z`)**: `Gxx` (Global Vol), `Hxy` (Global Vol Slide), `Kxx` (Key-Off -> `ECx`), `Pxy` (Pan Slide), `Rxy` (Multi-Retrig -> `E9y`), `Txy` (Tremor -> `7xy`), `X1x`/`X2x` (Extra Fine Porta -> `E1x`/`E2x`).
- **Başlangıç Speed / Tempo**: XM başlığındaki `defSpeed` ve `defTempo` değerleri ilk pattern'in 0. satırına `Fxx` olarak enjekte edilir.

---

## [4.1.8] — 2026-11-27 — SF2 Yönetimi, Genel SF2, MIDI / XM / XMOD Formatları ve Tam WAV Render

### SoundFont 2 (SF2) Klasör, Tekil Preset Combo ve Genel SF2
- **Ayrı SF2 Klasörü (`SF2 FOLDER`)**: `PATHS` ayar ekranına (5 satırlı yeni düzen) ayrı `SF2 FOLDER` tanımı eklendi ve `pt4_paths.cfg` (5 satır) kalıcı hâle getirildi.
- **Tekil SF2 Enstrüman & Combo Seçici**: Enstrüman olarak bir `.sf2` dosyası seçildiğinde doğrudan ilk preset atanır ve ayar paneli açılır. Ayar panelinde `PRESET [ < ] [ 000 Preset Adı v ] [ > ]` combo barı eklendi; `<`/`>` ile canlı preset değiştirilebilir, ortadaki combo kutusuna tıklanarak tüm bank/preset listesi sayfalı açılır menüden seçilebilir.
- **Genel SF2 (`GENERAL SF2`) ve Canlı Değişim**: `PATHS` penceresine ve `SYNTH/SF2/VSTI` menüsüne `GENERAL SF2` seçimi eklendi. Ayarlardan Genel SF2 değiştirildiğinde parçadaki tüm aktif SF2 enstrümanları anında yeni SoundFont dosyasına (`PT4Vst::replaceSf2File`) geçer (aynı bank/preset korunur, yoksa en yakın geçerli preset seçilir).

### Yeni Dosya Formatları ve Formatlar Arası Dönüşüm (`pt4_formats.h/.cpp`)
- **MIDI (`.mid`) Okuma & Yazma**:
  - SMF Type 0 / Type 1 import (tempo, track name, program change, bank select, note on/off, velocity, ch 10 davul desteği, 4–32 kanal otomatik ölçekleme).
  - MIDI yüklenirken kullanılan tüm enstrümanlar tanımlı `GENERAL SF2` dosyasından otomatik olarak `sf2:<dosya>#<bank>#<prog>` şeklinde enstrüman listesine eklenir (Genel SF2 tanımlı değilse yerleşik `synth:` karşılığı atanır).
  - Tracker şarkısını SMF Type 1 `.mid` olarak dışa aktarma (tempo, program change, velocity, note on/off).
- **MOD'a Otomatik Sample Bake (`pt4_bake_instruments_for_mod`)**:
  - `.mod` (veya `.xm`) olarak dışa aktarılırken PCM verisi boş olan SF2 / Synth / VSTi enstrümanları otomatik olarak C-2 (8287.14 Hz) 8-bit imzalı PCM sample olarak render edilir; klasik Amiga/ProTracker oynatıcılarda eksiksiz çalar.
- **FastTracker II (`.xm`) Okuma & Yazma**:
  - XM v1.04 import (8-bit & 16-bit delta-kodlu sample, sıkıştırılmış pattern verisi, 4–32 kanal) ve export (SF2/Synth otomatik bake destekli).
- **Özel `.xmod` Formatı (`PT4XMOD\0` v1)**:
  - MOD yapısından yola çıkarak genişletilmiş enstrüman & FX mimarisi: şarkı başlığı, pattern sırası, yazar/açıklama bilgileri, tüm pattern'ler, 64 enstrümanın PCM verisi + Synth/SF2/VSTi atamaları + ikili parametre/state blokları ve 32 kanal Track FX zinciri + state blokları tek dosyada saklanır.
- **Tüm Formatlar Arası Dönüşüm Menüsü**:
  - `DISK OP` ve `Ctrl+O` artık `.mod`, `.xmod`, `.xm`, `.mid` dosyalarını tek listeden açar.
  - Kaydetme (`SAVE`) sırasında uzantı belirtilmemişse `.MOD`, `.XMOD`, `.XM`, `.MID`, `.WAV` dönüşüm menüsü açılır.

### Tam Karışımlı WAV Render (VSTi + SF2 + Synth + FX)
- `saveWavFile` güncellendi: parçada VSTi, SF2, Synth veya Built-in/VST FX aktifse offline render sırasında `PT4Vst::render(...)` üzerinden tüm enstrüman ve efekt zinciri 48 kHz 16-bit stereo WAV dosyasına eksiksiz işlenir.

---

## [4.1.7] — 2026-11-27 — Canlı Visualizer, Dinamik Kanal Scope ve EDIT Modu İyileştirmeleri
- **Canlı Çalımda Visualizer**: `pt4_audio.cpp` güncellendi; şarkı durdurulmuşken klavye/piyano/VSTi/SF2/Synth ile canlı çalındığında 5 görselleştirici modunun tamamı (Stereo Scope, Multi-Channel Scope, Spectrum, VU Bars, Oscilloscope) anlık tepki verir.
- **Dinamik Kanal Sayısı**: `PT4Graphics::draw8ChannelScopes` 1–32 kanal arasında aktif kanal sayısına göre dinamik ızgara çizer.
- **EDIT Modunda Hex Sütun Koruması**: İmleç efekt/sample sütunundayken nota tuşuna basıldığında canlı ses çalar ve kullanıcıyı nota sütununa yönlendirir.

---

## [4.1.6] — 2026-11-27 — Slider Panel, VSTi Klavye Hook ve Piyano Oktav Kontrolü
- **Sürüklenebilir Slider Paneli (`ProcPanel`)**: Sayısal metin girişleri yerine fare ile sürüklenebilir kaydırıcılar ve anlamlı değer etiketleri (`SAW`, `LOWPASS` vb.) eklendi.
- **VSTi Penceresi Odaktayken PC Klavyesi**: `WH_KEYBOARD` hook (`pt4_vst.cpp`) ve `WM_APP+2/3` (`main.cpp`) ile VST2 eklenti penceresi açıkken PC klavyesinden nota çalınabilmesi sağlandı.
- **Oktav Geçişleri**: Piyano klavyesi sağ tık, Numpad `*`/`/` ve üst oktav sekmeleriyle 1–7 oktav kontrolü.

---

## [4.1.5] — 2026-11-27 — Yerleşik DSP Rack (18 FX, Rebirth Synth, SoundFont 2)
- **`pt4_dsp_fx.cpp`**: 18 dahili gerçek zamanlı DSP efekti (Reverb, Delay, Chorus, Flanger, Phaser, Distortion, Bitcrusher, EQ, Compressor, Auto-Filter, Tremolo vb.) eklendi.
- **`pt4_dsp_synth.cpp`**: 8 ses polifonik, 20 parametreli, 11 kategoride 222 hazır presetli Rebirth tarzı yerleşik synthesizer eklendi.
- **`pt4_dsp_sf2.cpp`**: Harici kütüphane gerektirmeyen tam SoundFont 2 (`.sf2`) okuyucu ve polifonik oynatıcı eklendi.

---

## [4.1.4] — Önceki Sürümler — Çekirdek ProTracker 4.1 Native (PC x64/x86)
- Klasik ProTracker MOD motoru (`libpt4`), 4–32 kanal genişletmesi, VST2 32-bit/64-bit host (`PT4Vst`), çoklu kanal mikser, piyano klavyesi, sample editörü ve 5 görselleştirici modu.
