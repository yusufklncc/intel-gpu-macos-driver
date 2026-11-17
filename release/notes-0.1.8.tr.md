GPU ve ekran için bir düzeltme sürümü: **başka bir uygulama GPU belleğini bıraktığında artık bir GPU programı hata
almıyor** (0.1.7'nin bilinen sorunu: Safari açıkken Geekbench OpenCL), **arka planı yoğun bulanık web sayfaları akıcı
çalışıyor** ve **açılışta kapalı olan bir monitör**, açıldığında en yüksek yenileme hızını ve Değişken yenilemeyi geri
alıyor. Yalnızca iki çekirdek sürücüsü değişti (`IntelXe.kext`, `IntelXeFB.kext`); güncellerken EFI'deki
`IntelXe.kext`'i değiştirin.

> [!WARNING]
> Deneysel. Tek bir makinede, tek bir kartla (Arc B580) test edildi; Arc B570, Pro B60 ve Pro B50 destekleniyor ama
> test edilmedi. Apple imzası yok; SIP'in ve AMFI'nin gevşetilmesi ve OpenCore gerekir. Kurmadan önce çalışan bir
> EFI'yi USB bellekte hazır tutun.

> [!NOTE]
> Yapay zekâ desteğiyle geliştirildi: kodu, her derlemeyi gerçek donanımda test eden proje sahibinin yönetiminde
> Anthropic'in Claude Opus 5.5 modeli (High çaba düzeyi) yazdı.

### Öne çıkanlar

- **Başka bir uygulama GPU belleğini bıraktığında GPU hatası yok.** 0.1.7'de Safari açıkken (arka planda bile) Geekbench
  7 OpenCL gibi ağır bir OpenCL programı bir GPU hatasıyla (`MEMORY_CAT_ERROR`) düşebiliyordu. Neden Safari'nin kendi
  işi değildi: bir uygulama GPU belleğini bıraktığında sürücü, GPU'ya önbelleğindeki adres çevirilerini atmasını
  söyler (TLB geçersizlemesi). Sürücü bunun "ağır" türünü istiyordu; bu GPU'da ağır tür, yoldaki bütün işler
  yerleşene kadar her motoru durduruyor ve GPU'nun yazılımı yaklaşık 27 mikrosaniye sonra başka uygulamanın çalışan
  hesaplama işini sıfırlıyordu. Bırakılan belleğin zaten bırakan uygulamanın kendi GPU işlerinin bitmesini beklediği
  yerlerde sürücü artık "hafif" türü kullanıyor; o yalnızca çevirileri atıyor, bellek de yine o işler bittikten sonra
  geri veriliyor. Ayrıca, Linux'taki gibi, GPU yazılımından hatanın türünü istiyor ve video belleğini ancak temizlenmesi
  bittikten sonra geri veriyor. B580'de: 17 koşunun 17'si hatasız (Safari açıkken ve Geekbench çalışırken bellek
  bırakan bir test programıyla); önceden Safari açıkken 6 koşunun 5'inde hata vardı.
- **Yoğun bulanıklıkta akıcılık.** Büyük bulanık arka planları olan sayfalar (buzlu cam temaları, yarı saydam
  paneller), güç yöneticisinin seçtiği hızda GPU saatinin verebileceğinden fazlasını istiyordu; bu yüzden kareler
  kaçıyordu. GPU saat takviyesi artık kaçan karelerin sayısına göre uyarlanıyor: GPU saatini kademe kademe yükseltiyor
  (2000 MHz, 2400 MHz, en yüksek), kaçırmaların durup durmadığına bakıyor; daha yüksek saat işe yaramazsa yeniden
  denemeden önce bekliyor (2 saniye, her seferinde iki katı, en çok 30 saniye). B580'de yoğun arka plan bulanıklığı olan
  bir sayfa 180 Hz'te saniyede yaklaşık 90 kareden 173-177 kareye çıktı. Video oynatma ve boşta duran masaüstü
  değişmedi.
- **Açılışta kapalı olan bir monitör.** Mac, monitör kapalıyken ya da bekleme modundayken açılırsa ekran sürücüsü
  monitörün tanımını (EDID) okuyamıyor ve sabit bir mod listesiyle kalıyordu: en fazla 165 Hz ve Değişken yenileme yok.
  `IntelXeFB.kext` artık monitör uyandığında (uzun bir hotplug sinyali) EDID'i yeniden okuyor, mod listesini ve Değişken
  yenilemeyi yeniden kuruyor ve macOS'a bildiriyor; 180 Hz ve Değişken yenileme yeniden başlatmadan geri geliyor.

### Paketler

| Dosya | Ne için | Nerede açılmalı |
|---|---|---|
| `IntelXe-Manager-0.1.8.zip` | IntelXe Manager uygulaması (macOS 15 ve sonrası; sürüm numarası dışında değişmedi) | macOS |
| `IntelXeManager-0.1.8-win-x64.zip` | Windows için IntelXe Manager: Windows'tan 2. ve 4. aşamalar, bilgisayarın denetimi, kurulum adımları, raporlar (sürüm numarası dışında değişmedi) | Windows 10 ya da 11 (x64) |
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe | macOS |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (aynı kaynaklar; Sequoia'da yeniden denenmedi) | macOS |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | OpenCore parçaları: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (isteğe bağlı), `IntelXe-EFI.ps1` ve `efi-rules.json` | herhangi bir sistem |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip` | isteğe bağlı: Mesa'nın Zink'i üzerinden OpenGL (0.1.5'in ikili dosyaları; kurulu ANV'yi kullanıyor) | macOS |
| `intel-gpu-macos-driver-0.1.8-vulkan.zip` | isteğe bağlı, deneysel: Wine için Vulkan (0.1.5'in ikili dosyaları) | macOS |
| `xe-probe-stick-0.1.0.img.zip` | isteğe bağlı, deneysel: sürücünün henüz desteklemediği Intel GPU'ları için Xe tarama belleği görüntüsü (0.1.5'ten beri aynı görüntü) | bir USB belleğe yazılır |

0.1.8 için yeniden derlenenler: `IntelXe.kext`, `IntelXeFB.kext`. Değişmeyen kaynaklardan yalnızca sürüm numarası için
yeniden derlenenler: Metal sürücüsü (iki kopyası da), `HybridPM.kext`, IntelXe Manager (macOS ve Windows). 0.1.7'dekilerle
aynı dosyalar: Mesa'nın Vulkan sürücüsü, shader çeviricisi, `NMXAccel.kext`, `NMXAGDC.kext`, video eklentileri ve FFmpeg
(her paketteki `SOURCES.md` bütün ikili dosyaları listeliyor).

Sağlama toplamları: `intel-gpu-macos-driver-0.1.8.sha256`, projenin anahtarıyla
`intel-gpu-macos-driver-0.1.8.sha256.sig` içinde imzalı; Windows uygulamasının zip'ini ve tarama belleği görüntüsünü
de listeliyor. Kurulum rehberi: her macOS paketinde `README-INSTALL.tr.md` ve
[depoda](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.tr.md) (İngilizcesi
`README-INSTALL.md`).

### 0.1.7'den yükseltme

1. Paketi kurun (uygulamada *v0.1.8 sürümünü indir*, sonra *Bu paketi kur*; ya da `sudo ./install.sh --apply`). Bu adım
   yeni `IntelXeFB.kext`'i kurar.
2. Yeniden başlatmadan önce **EFI'deki `IntelXe.kext`'i değiştirin**: macOS'ta uygulamanın EFI sayfası ya da
   `sudo ./efi.sh --apply`; Windows'ta Windows için IntelXe Manager (EFI sayfası, *IntelXe.kext ve SSDT-ARCOFF
   (4. aşama)*) ya da `IntelXe-EFI.ps1`; ya da elle. `config.plist` kaydı olduğu gibi kalır. Kullanılıyorsa
   `HybridPM.kext`'i de aynı adım değiştirir. GPU hatası düzeltmesi ve bulanıklık takviyesi `IntelXe.kext`'in içinde:
   EFI'de 0.1.7'ninki kalırsa ikisi de gelmez.
3. Safari için sistem diski kopyasını kurduysanız bu paketinkini de kurun (uygulamanın Sürücü sayfası, *Safari ve
   WebKit*; ya da `sudo ./system-volume/ssv-install.sh --apply`). İçindeki Metal sürücüsü yalnızca sürüm numarası için
   yeniden derlendi; siz kurana kadar `install.sh`, her süreç `/Library` kopyasını kullansın diye
   `NVMTLDriver.use-library` dosyasını oluşturur, `ssv-install.sh --apply` de bu dosyayı yeniden siler.
4. Yeniden başlatın.

0.1.6'dan geliyorsanız bu adımları yapın, sonra 0.1.7'nin 5. adımını (yeniden başlattıktan sonra simge önbelleklerini
bir kez temizlemek) uygulayın. 0.1.5 ya da öncesinden geliyorsanız aradaki her sürümün notlarını da okuyun; 0.1.4 ya
da öncesinden geliyorsanız önce rehberin yükseltme bölümünü izleyin.

### Düzeltilenler

- `IntelXe.kext`: başka bir uygulama GPU belleğini bırakırken çalışan bir OpenCL ya da hesaplama programında GPU
  hataları (`MEMORY_CAT_ERROR`); en sık Safari açıkken (0.1.7'nin bilinen sorunu, yukarıda).
- `IntelXe.kext`: arka planı yoğun bulanık sayfalarda kaçan kareler (yukarıda).
- `IntelXeFB.kext`: açılışta kapalı ya da bekleme modunda olan bir monitör, en yüksek yenileme hızı ve Değişken yenileme
  olmadan sabit bir mod listesinde kalıyordu (yukarıda).

### Geliştiriciler için

- TLB geçersizlemeleri: `debug.intelxe.tlb_op` (yalnızca A/B testleri için: 0. bit önbellek boşaltmasını kaldırır, 1.
  bit her yerde hafif türü, 2. bit her yerde ağır türü, yani eski davranışı zorlar; 0 politikadır). GuC'ye gönderilen
  `OPT_IN_FEATURE_EXT_CAT_ERR_TYPE`, hatanın türünü mevcut "G2H MEMORY_CAT_ERROR" log satırına koyuyor. Yeniden üretme
  programı `user/tests/metal/churnmtl.m`, ikinci bir süreçten döngü içinde bellek bırakıyor. Tasarım ve ölçümler:
  `docs/design/DESIGN-cat-fault.md`, *tlblite* bölümü.
- GPU saat takviyesi: `debug.intelxe.disp_boost_adapt` (1, varsayılan: uyarlamalı kademeler; 2, yalnızca en yüksek
  kademe; 0, 0.1.7'nin düz süreli takviyesi) ve `debug.intelxe.disp_boost_misses` (1, kaçan kare tetikleyicisi);
  `debug.intelxe.disp_boost_stats` kademeleri ve kararları gösteriyor. Host testi
  `kernel/IntelXe/tests/dispboost_test.cpp`; tasarım `docs/design/DESIGN-display-boost.md` içinde.
- Hotplug'da EDID: `debug.intelxefb_edidinfo` ve `debug.intelxefb_hpdinfo` neyin ne zaman okunduğunu gösteriyor;
  `debug.intelxefb_edid_reprobe`'a yazmak yeniden okumayı hemen yapıyor. Host testi
  `kernel/IntelXeFB/tests/edidhpd_test.cpp`.
- Ölçülüp olduğu gibi bırakılanlar: GuC düşük gecikme ipucu varsayılan olarak kapalı kalıyor, `ANV_UFENCE` isteğe bağlı
  kalıyor (ikisi de 0.1.7'nin yığınında Geekbench 7 OpenCL'i değiştirmedi); Zink'in descriptor buffer'ları ile
  descriptor set'leri ANV'de artık aynı maliyette (`docs/design/DESIGN-zink-gpu-gap.md`, 7. bölüm).

### Bilinen sorunlar

- **Bu sürüm B580'de paket olarak:** TODO (sürüm adayı koşusu).
- **Sürüm adayının çekirdek sürücüsünde bir kez görülen GPU hatası:** 17 Kasım'da Geekbench 7 OpenCL sırasında,
  başka bir uygulamanın işinde iki `MEMORY_CAT_ERROR` ve bir GPU sıfırlaması (Geekbench'in kendisi normal bitip skor
  verdi). Ardından yeniden başlatmanın hemen sonrası da dahil 18 koşuda tekrarlanmadı. Bir `MEMORY_CAT_ERROR`
  görürseniz lütfen IntelXe Manager'dan rapor gönderin.
- **HiDPI modları açıkken yeniden başlattıktan sonraki ilk saniyeler:** yaklaşık 10 saniye boyunca ekranın sol üst
  çeyreğinde duvar kağıdının yarım boyutlu bir kopyası görünüyor; macOS masaüstünü varsayılan 1280x720 boyutunda
  başlatıyor, sizin boyutunuzu ancak oturum açıldıktan sonra uyguluyor. Ekran ayarında bunu değiştiren bir şey yok;
  HiDPI boyutu kullanmıyorsanız modları kapatın.
- **Değişken yenileme animasyonları takıltıyor** (0.1.7 ve öncesinde de): Sistem Ayarları > Ekranlar > Yenileme hızı'nda
  *Değişken* seçiliyken masaüstü saniyede 40-50 karenin, hatta daha azının altına düşebiliyor (B580'de IntelXe
  Manager'ın akıcılık testi: Değişken'de 4-49 fps, sabit 180 Hz'te 179,9). Düzelene kadar sabit bir yenileme hızı seçin.
- **4K bir panelde ölçeklenmiş 2560x1440 mod görüntüyü bozuyor** (issue #10, 0.1.4'ten beri); bildirenin tanılama
  verilerini bekliyoruz. O zamana kadar panelin kendi modunu ya da başka bir ölçeklenmiş modu kullanın.
- **3440x1440 bir panelde 4. aşama** (issue #7) host testinde denetleniyor ama henüz böyle bir panelde çalışmadı. Bir
  ekran görüntüsü eski bir kare gösterirse `/Library/GPUBundles/nvmtl/nvrm610.conf` içindeki
  `NVMTL_SCANOUT_READBACK=1` tam okumayı geri getirir (WindowServer bir sonraki yeniden başlatmada alır); lütfen
  bildirin.
- **Geekbench'in Background Blur ve Super Resolution testleri** Windows'takinden düşük: Geekbench her küçük GPU işini
  sırayla bekliyor ve bir işin gidiş-dönüşü burada daha pahalı. Henüz düzeltilmedi.
- Gerisi 0.1.7'deki gibi: OpenCL, Geekbench 6'da 0.1.4'ün çekirdek sürücüsüne göre yaklaşık %3,5 daha yavaş;
  `ocvalidate`, `ResizeAppleGpuBars = 10` için uyarıyor (10'da bırakın); açılış korumasının hızlandırmayı durdurduğu
  bir açılış firmware'in framebuffer'ıyla açılmalı (henüz donanımda denenmedi); Windows için IntelXe Manager henüz
  gerçek bir EFI bölümünü değiştirmedi ve henüz hiçbir bilgisayar onun yaptığı bir EFI, USB kurulum belleği ya da
  tarama belleğiyle açılmadı; Windows uygulamasının kod imzası yok; B570, Pro B60 ve Pro B50 test edilmedi;
  DisplayPort'ta tek monitör; Safari, Intel GPU'larda WebGPU `timestamp-query` sunmuyor.

### Teşekkürler

- 0.1.7'yi test edip issue #8 ve #9 düzeltmelerini doğruladığı için `@mydogbro-beep`'e.
- Her sürümde olduğu gibi: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` ve i915, Mesa, FFmpeg,
  Emil J. Tywoniak'ın Xe2 VDEnc çalışması ve Lilu (acidanthera); README'ye bakın.
