GPU, ekran ve Metal sürücüsü için bir düzeltme sürümü: **başka bir uygulama GPU belleğini bıraktığında görülen GPU
hataları çok daha seyrek** (0.1.7'nin bilinen sorunu: Safari açıkken Geekbench OpenCL; henüz tamamen gitmedi, Bilinen
sorunlar'a bakın), **arka planı yoğun bulanık web sayfaları akıcı çalışıyor**, **açılışta kapalı olan bir monitör**,
açıldığında en yüksek yenileme hızını ve Değişken yenilemeyi geri alıyor, **Memoji seçici, kilit ekranı ve Spotlight
artık Metal sürücüsünde çökmüyor** ve **B550 ve diğer AMD anakartlarında SSDT-ARCOFF'u EFI araçları hazırlıyor**.
Güncellerken EFI'deki `IntelXe.kext`'i değiştirin.

> [!WARNING]
> Deneysel. Tek bir makinede, tek bir kartla (Arc B580) test edildi; Arc B570 bir kullanıcının bildirdiğine göre
> çalışıyor (issue #1); Pro B60 ve Pro B50 destekleniyor ama test edilmedi. Apple imzası yok; SIP'in ve AMFI'nin gevşetilmesi ve OpenCore gerekir. Kurmadan önce çalışan bir
> EFI'yi USB bellekte hazır tutun.

> [!NOTE]
> Yapay zekâ desteğiyle geliştirildi: kodu, her derlemeyi gerçek donanımda test eden proje sahibinin yönetiminde
> Anthropic'in Claude Opus 5.5 modeli (High çaba düzeyi) yazdı.

### Öne çıkanlar

- **Başka bir uygulama GPU belleğini bıraktığında çok daha az GPU hatası.** 0.1.7'de Safari açıkken (arka planda
  bile) Geekbench 7 OpenCL gibi ağır bir OpenCL programı bir GPU hatasıyla (`MEMORY_CAT_ERROR`) düşebiliyordu. Neden Safari'nin kendi
  işi değildi: bir uygulama GPU belleğini bıraktığında sürücü, GPU'ya önbelleğindeki adres çevirilerini atmasını
  söyler (TLB geçersizlemesi). Sürücü bunun "ağır" türünü istiyordu; bu GPU'da ağır tür, yoldaki bütün işler
  yerleşene kadar her motoru durduruyor ve GPU'nun yazılımı yaklaşık 27 mikrosaniye sonra başka uygulamanın çalışan
  hesaplama işini sıfırlıyordu. Bırakılan belleğin zaten bırakan uygulamanın kendi GPU işlerinin bitmesini beklediği
  yerlerde sürücü artık "hafif" türü kullanıyor; o yalnızca çevirileri atıyor, bellek de yine o işler bittikten sonra
  geri veriliyor. Ayrıca, Linux'taki gibi, GPU yazılımından hatanın türünü istiyor ve video belleğini ancak temizlenmesi
  bittikten sonra geri veriyor. B580'de: 17 koşunun 17'si hatasız (Safari açıkken ve Geekbench çalışırken bellek
  bırakan bir test programıyla); önceden Safari açıkken 6 koşunun 5'inde hata vardı. Sonraki koşularda başka türden,
  daha seyrek bir hata yine görüldü (Bilinen sorunlar).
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
- **nullmoth 3.0 ve 3.1'den Metal sürücüsü düzeltmeleri.** Memoji seçici ve kilit ekranı Apple'ın VFX'inde çökebiliyordu:
  VFX'in ışın izleme kernel'lerinden bazıları derlenemiyor, VFX de sıfır iş parçacığı sayısına bölüyordu. Shader
  çeviricisi artık bunları derliyor (önceden reddedilen 10 kernel). Sistem Ayarları > Ekranlar daha hızlı açılıyor
  (sürücü, çeviricinin cevabını her shader kitaplığı için saklıyor, yeniden sormuyor); WindowServer her yüzeyi her
  kullanımda değil, komut tamponu başına bir kez işaretliyor; kareleri VideoToolbox ile dönüştüren videolarda dönüştürme
  kernel'i artık her karede yeniden taranmıyor. Böylece masaüstü ve video oynatma WindowServer'a daha az yük getiriyor.
- **Spotlight artık shader önbelleğinde çökmüyor.** Bir önbellek yolunu dosya adına çevirmek bir istisna fırlatabiliyordu
  (dosya sisteminde karşılığı olmayan bir karakter içeren bir ad) ve bu, Metal Performance Shaders kernel'lerini
  yüklerken Spotlight'ı düşürüyordu. Böyle bir önbellek kaydı artık çökmeden atlanıyor (saklanmıyor); log da
  karakteri gösteriyor.
- **B550 ve diğer AMD anakartlar: üç seviyeli SSDT-ARCOFF.** Anakartın ACPI tabloları kartın kendi upstream portunu değil
  yalnızca PCIe kök portunu adlandırıyorsa (AMD B550, issue #1) `efi.sh`, `IntelXe-EFI.ps1` ve IntelXe Manager (macOS
  ve Windows) `SSDT-ARCOFF`'u uyarlayamıyor ve dışarıda bırakıyordu. Artık kök portu adlandırıp upstream portu tabloda
  tanımlıyorlar (iki yerine üç seviye); tablo, iasl'in derlediğiyle bayt bayt aynı. IntelXe Manager'ın EFI sayfası portu
  kök portunun altındaki bir PCI köprüsü olarak gösteriyor. Rehber bunu ve Sistem Bilgisi'nin GPU için gösterdiği
  "Gen1 x1"in kartın kendi anahtarının içindeki bağlantı olduğunu açıklıyor (yuvanın bağlantısı tanılama raporunun
  özetinde).
- **Metal sürücüsünde kamera önizlemeleri.** Metal sürücüsü, CoreVideo'nun kamera karelerini Metal'e verdiği iki 4:2:2
  piksel biçimini (`GBGR422`, `BGRG422`) reddediyordu; bu yüzden Metal ile çizilen bir kamera önizlemesi siyah
  kalıyordu. Artık bunları nullmoth'taki gibi oluşturuyor: çözülmüş renkleri tutan bir doku, CPU ya da küçük bir GPU
  dönüştürme geçişi tarafından dolduruluyor. Varsayılan olarak açık; `/Library/GPUBundles/nvmtl/nvrm610.conf` içindeki
  `NVMTL_YUV422=0` kapatır. Derleme Mac'inde denetlendi (host testi; GPU testi Apple'ın kendi sürücüsünde geçiyor);
  B580'de henüz çalışmadı.

### Paketler

| Dosya | Ne için | Nerede açılmalı |
|---|---|---|
| `IntelXe-Manager-0.1.8.zip` | IntelXe Manager uygulaması (macOS 15 ve sonrası; EFI sayfası üç seviyeli SSDT-ARCOFF'u gösteriyor) | macOS |
| `IntelXeManager-0.1.8-win-x64.zip` | Windows için IntelXe Manager: Windows'tan 2. ve 4. aşamalar, bilgisayarın denetimi, kurulum adımları, raporlar (artık üç seviyeli SSDT-ARCOFF, AMD işlemciler ve sanal makinelerle) | Windows 10 ya da 11 (x64) |
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe | macOS |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (aynı kaynaklar; Sequoia'da yeniden denenmedi) | macOS |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | OpenCore parçaları: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (isteğe bağlı), `IntelXe-EFI.ps1` ve `efi-rules.json` | herhangi bir sistem |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip` | isteğe bağlı: Mesa'nın Zink'i üzerinden OpenGL (0.1.5'in ikili dosyaları; kurulu ANV'yi kullanıyor) | macOS |
| `intel-gpu-macos-driver-0.1.8-vulkan.zip` | isteğe bağlı, deneysel: Wine için Vulkan (0.1.5'in ikili dosyaları) | macOS |
| `xe-probe-stick-0.1.0.img.zip` | isteğe bağlı, deneysel: sürücünün henüz desteklemediği Intel GPU'ları için Xe tarama belleği görüntüsü (0.1.5'ten beri aynı görüntü) | bir USB belleğe yazılır |

0.1.8 için yeniden derlenenler: `IntelXe.kext`, `IntelXeFB.kext`, Metal sürücüsü (iki kopyası da) ve shader çeviricisi
(nullmoth 3.0/3.1, Spotlight düzeltmesi), Mesa'nın Vulkan sürücüsü (`0110` yaması, Chromium'un GPU sandbox'ı),
`NMXAccel.kext` (yeni tanılamalar, isteğe bağlı bir sunum anahtarı), `HybridPM.kext` (Lunar Lake, PR #13), IntelXe
Manager (macOS ve Windows: üç seviyeli SSDT-ARCOFF ve Core Ultra 200S/200V için HybridPM; macOS: rapor düzeltmeleri;
Windows: AMD işlemciler ve sanal makineler); `efi.sh` ve `IntelXe-EFI.ps1` de bununla değişti. 0.1.7'dekilerle aynı
dosyalar: `NMXAGDC.kext`, video eklentileri, FFmpeg ve `SSDT-ARCOFF.aml`; sistem birimi kopyası artık video
eklentilerini ve FFmpeg'i de, kurulum adları yeniden yazılmış olarak taşıyor (her paketteki `SOURCES.md` bütün ikili
dosyaları ve nereden geldiklerini listeliyor).

Sağlama toplamları: `intel-gpu-macos-driver-0.1.8.sha256`, projenin anahtarıyla
`intel-gpu-macos-driver-0.1.8.sha256.sig` içinde imzalı; Windows uygulamasının zip'ini ve tarama belleği görüntüsünü
de listeliyor. Kurulum rehberi: her macOS paketinde `README-INSTALL.tr.md` ve
[depoda](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.tr.md) (İngilizcesi
`README-INSTALL.md`).

### 0.1.7'den yükseltme

1. Paketi kurun (uygulamada *v0.1.8 sürümünü indir*, sonra *Bu paketi kur*; ya da `sudo ./install.sh --apply`). Bu adım
   yeni `IntelXeFB.kext`'i, `NMXAccel.kext`'i ve Metal sürücüsünü kurar.
2. Yeniden başlatmadan önce **EFI'deki `IntelXe.kext`'i değiştirin**: macOS'ta uygulamanın EFI sayfası ya da
   `sudo ./efi.sh --apply`; Windows'ta Windows için IntelXe Manager (EFI sayfası, *IntelXe.kext ve SSDT-ARCOFF
   (4. aşama)*) ya da `IntelXe-EFI.ps1`; ya da elle. `config.plist` kaydı olduğu gibi kalır. Kullanılıyorsa
   `HybridPM.kext`'i de aynı adım değiştirir. GPU hatası düzeltmesi ve bulanıklık takviyesi `IntelXe.kext`'in içinde:
   EFI'de 0.1.7'ninki kalırsa ikisi de gelmez. B550'de ya da kart portu için önceden `SSDT-ARCOFF` olmayan başka bir
   anakartta aynı adım artık üç seviyeli tabloyu ekliyor.
3. Safari için sistem diski kopyasını kurduysanız bu paketinkini de kurun (uygulamanın Sürücü sayfası, *Safari ve
   WebKit*; ya da `sudo ./system-volume/ssv-install.sh --apply`). İçindeki Metal sürücüsü bu sürümün düzeltmelerini
   taşıyor; siz kurana kadar `install.sh`, her süreç `/Library` kopyasını kullansın diye
   `NVMTLDriver.use-library` dosyasını oluşturur, `ssv-install.sh --apply` de bu dosyayı yeniden siler.
4. Yeniden başlatın.

0.1.6'dan geliyorsanız bu adımları yapın, sonra 0.1.7'nin 5. adımını (yeniden başlattıktan sonra simge önbelleklerini
bir kez temizlemek) uygulayın. 0.1.5 ya da öncesinden geliyorsanız aradaki her sürümün notlarını da okuyun; 0.1.4 ya
da öncesinden geliyorsanız önce rehberin yükseltme bölümünü izleyin.

### Düzeltilenler

- `IntelXe.kext`: başka bir uygulama GPU belleğini bırakırken çalışan bir OpenCL ya da hesaplama programında GPU
  hataları (`MEMORY_CAT_ERROR`); en sık Safari açıkken (0.1.7'nin bilinen sorunu, yukarıda): çok daha seyrek, ama
  tamamen gitmedi (Bilinen sorunlar).
- `IntelXe.kext`: arka planı yoğun bulanık sayfalarda kaçan kareler (yukarıda).
- `IntelXeFB.kext`: açılışta kapalı ya da bekleme modunda olan bir monitör, en yüksek yenileme hızı ve Değişken yenileme
  olmadan sabit bir mod listesinde kalıyordu (yukarıda).
- `IntelXeFB.kext`: *Değişken* yenilemede masaüstü takılıyordu (0.1.7'nin bilinen sorunu; IntelXe Manager'ın akıcılık
  testinde 4-49 fps, sabit 180 Hz'te 179,9). Değişken yenileme çalışırken panelin yenileme penceresi artık Linux'taki
  gibi modun kendi penceresi olarak kalıyor; böylece hazır bir kare panele panelin en kısa karesi içinde ulaşıyor.
  Önceden sürücü pencereyi her karede yeniden yazıyordu ve hazır bir kare en uzun kare kadar bekleyebiliyordu.
  Derlendi ve host testinden geçti; B580'de henüz doğrulanmadı (Bilinen sorunlar).
- Tanılama raporu (`tools/report`, IntelXe Manager'ın Rapor sayfası): 0.1.4-0.1.7 ile alınan raporlar neredeyse her
  adımı "zaman aşımı" olarak işaretliyor ve sürücü sayaçlarının çoğunu kaybediyordu (GPU yükü değil, toplayıcının süre
  sınırındaki bir hata). Düzeltildi: sürücünün sayaçları artık ilk önce, her biri 2 saniyelik bir sınırla okunuyor ve bir
  adım yalnızca süresi gerçekten dolduğunda zaman aşımı sayılıyor. Kare hızı örneği, IntelXe Manager ilerleme
  animasyonunu durdurmuşken alınıyor; uygulamanın kendi dönen göstergesi artık masaüstünün yeniden çizimi sayılmıyor.
- Metal sürücüsü: Memoji seçici ve kilit ekranı VFX'te çöküyordu (çeviricinin reddettiği ışın izleme kernel'leri);
  Spotlight, bir shader önbelleği yolunun dosya sisteminde karşılığı olmadığında çöküyordu (issue #1, yukarıda).
- Metal sürücüsü: bir tampon artık hiçbir zaman çok örnekli (multisample) bir görüntüye kopyalanmıyor (kopya reddedilip
  log'a yazılıyor) ve oluşturulurken reddedilen bir aygıt, GPU'ları listeleyen süreci artık çökertmiyor (nullmoth 3.0).
- Mesa'nın Vulkan sürücüsü: Chrome, Edge ve diğer Chromium 157+ tarayıcılarda GPU hızlandırması yoktu, çünkü GPU
  sandbox'ları artık Mesa'nın paylaşımlı bellek dosyasını geçici klasörde oluşturmasına izin vermiyor; Mesa onu artık
  sandbox'ın izin verdiği klasörde oluşturuyor (`0110` yaması, issue #11).
- Metal sürücüsü: Metal ile çizilen kamera önizlemeleri siyah kalıyordu (4:2:2 dokular, yukarıda).
- Metal sürücüsünün Metal 4 katmanı (hâlâ isteğe bağlı: `NVMTL_METAL4=1`): commit geri bildirim işleyicileri artık
  uygulamayı çökertmiyor, Metal 4 render geçişlerinde derinlik ve stencil testleri çalışıyor, komut tamponlarına
  bölünmüş bir geçiş bütün parçalarını koruyor, hızlandırma yapıları oluşturuluyor, yenileniyor, kopyalanıp
  sıkıştırılıyor (önceden oluşturma atlanıyor, diğer çağrılar uygulamayı durduruyordu) ve argüman tablolarıyla
  bağlanıyor; tensör kopyaları da artık uygulamayı durdurmuyor. Host testinden geçti (`user/tests/plugin/m4_host.m`) ve
  Apple'ın kendi sürücüsünde çalıştı (`user/tests/metal/mtl4_e2e.m`); B580'de henüz çalışmadı.
- `efi.sh`, `IntelXe-EFI.ps1` ve IntelXe Manager: kartın upstream portunun ACPI adı olmayan anakartlarda `SSDT-ARCOFF`
  yoktu (B550, issue #1, yukarıda). `efi.sh` ayrıca tablomuz yüklü olup yazdığı EFI'de olmadığında da onu tanıyor.
- IntelXe Manager, `ssv-install.sh --check` ve tanılama raporu, kurulduğu macOS derlemesinin ta kendisinde eksik olan
  sistem birimi kopyasına "bir macOS güncellemesi kaldırdı" diyordu. Onu bir güncelleme kaldırmadı: macOS onu içermeyen
  bir anlık görüntüden açıldı (`--apply` sonrasındaki yeniden başlatma onun hazırladığı anlık görüntüyü açmadı ya da
  mühürlü olan yeniden açıldı). Artık bunu söylüyor ve kopyayı yeniden kurup yeniden başlatmayı istiyorlar; `--apply`
  ile yeniden başlatma arasında `ssv-install.sh --check` RESTART diyor (çıkış kodu 6) (issue #11).
- Metal sürücüsü: çok pencere açıkken (WindowServer'ın birleştirmesi bir karede çoğu zaman 15 ile 50 arası paylaşılan
  yüzey okuyor) bir gönderimin yalnızca ilk 8 yüzeyi GPU'da yazarlarını bekliyordu; ötekiler bir uygulama onları hâlâ
  çizerken okunabiliyor, arkadaki hareketli Electron ve Chromium pencereleri başka bir pencere öne gelince
  titriyordu. Bir gönderim artık 64 yüzeyi kendi içinde, fazlasını yığında izliyor; örtük eşitleme günlük satırı
  gönderim başına en yüksek sayıyı ve izlenemeyen yüzeyleri veriyor. `@yuanshuai2017`'ye teşekkürler (PR #16). B580'de
  henüz çalışmadı.

### Diğer değişiklikler

- **Safari: donanımla video çözme.** Sistem birimi kopyası kuruluysa Safari AV1 ve VP9 videoyu (Apple'ın donanım kod
  çözücüsünün çalışamadığı yerde H.264 ve HEVC'yi de) sürücünün VideoToolbox eklentileriyle GPU'da çözebiliyor: kopya artık onları ve FFmpeg'i paketin içinde
  (`Contents/Frameworks/nvmtl`, birbirlerine orada bağlı) taşıyor; Safari'nin GPU süreci onları yalnızca oradan
  yükleyebiliyor ve Metal sürücüsü de oradan yüklüyor. WebKit için hâlâ isteğe bağlı:
  `sudo touch /Library/GPUBundles/nvmtl/intelxedec-webkit`, sonra Safari'yi yeniden başlatın (kapatmak için dosyayı
  silin). IntelXe Manager ve `ssv-install.sh --check` kod çözücüleri olmayan bir sistem birimi kopyasını artık "bu
  paketinkinden farklı" sayıyor; bu paketin kopyasını kurun. Safari'deki 4K ölçümleriyle bunun değdiğini gösteren
  `@yuanshuai2017`'ye teşekkürler (PR #16). B580'de henüz çalışmadı.
- **Fetch sırası için hızlı yol.** Framebuffer fetch sıralama analizi (`NVMTL_FETCH_OVERLAP`), yalnızca ortak kenar ya
  da köşelerde buluşan eksene hizalı dörtgenlerden oluşan bir çizimin (CoreAnimation ızgaraları, glifler, bulanıklık
  karoları) örtüşmediğini üçgenlerini ikişer ikişer denemeden kanıtlıyor, kalan denemeleri de 16'lık bloklarla (SSE2)
  eliyor: host ölçümünde böyle çizimlerde 5 ile 15 kat hızlı. Sonuç güvenli ama eski ikili denemeyle bit bit aynı
  değil (sınırında payın birkaç ulp'i; host testleri denetliyor). `@yuanshuai2017`'ye teşekkürler (PR #16).

- **HybridPM: Lunar Lake.** `HybridPM.kext` artık Lunar Lake'i (Core Ultra 200V, model 0xBD) destekliyor: P
  çekirdekleri 86,957 MHz'lik birimlerle sayıyor (Linux'un `HYBRID_SCALING_FACTOR_LNL`'i), MSR okumaları da
  `_rdmsr_carefully` ile korunuyor. `@yuanshuai2017`'ye teşekkürler (PR #13, bir Core Ultra 5 228V'de denendi).
- **EFI araçlarında HybridPM.** `efi.sh`, `IntelXe-EFI.ps1` ve IntelXe Manager (macOS ve Windows) `HybridPM.kext`'i hiçbir
  Core Ultra'ya eklemiyordu. Artık Core Ultra 200S masaüstü (Arrow Lake) ve 200V (Lunar Lake) işlemcilere ekliyorlar:
  işlemcinin gerçek modelini okuyabildikleri yerde ona bakarak (Windows'ta; macOS'ta OpenCore'un `Cpuid1Data`'sı onu
  değiştirmiyorsa), yoksa adına bakarak (K, KF, F, T harfli ya da harfsiz Core Ultra 2xx ve 2xxV). Öteki Core Ultra
  modellerine hâlâ dokunulmuyor.
- **Windows uygulaması.** Kart denetimi bulduğu kartın adını söylüyor (bir Pro B50'ye B570'ten söz ediliyordu); B570
  bir kullanıcının bildirdiğine göre çalışan kart olarak görünüyor. AMD işlemci artık EFI oluşturma dışındaki kurulum
  adımlarını engellemiyor (EFI oluşturucu yalnızca Intel işlemciler için EFI yapıyor; başka yolla yapılmış bir EFI'yle
  kalan adımlar sürüyor). Sanal makinede uygulama bunu söylüyor (CPUID'nin hipervizör biti, sistemin üreticisi ve
  modeli) ve rehberin sanal makine notlarını gösteriyor.
- **`efi.sh`: sanal makineler.** GPU bir sanal makineye geçirildiğinde `SSDT-ARCOFF` sanal makinenin düzenine
  uyarlanıyor: GPU'nun kendisi QEMU tarafından adlandırılmışsa sıfır, yalnızca kök portu adlandırılmışsa bir seviye;
  iasl'ın derlediğiyle bayt bayt aynı. QEMU'nun ACPI PCI hotplug'ı açıksa tablo eklemiyor ve onu kapatan ayarı
  söylüyor. Kurulum rehberinde ve sitede yeni bir bölüm var: *AMD işlemciler ve sanal makineler* (issue #15).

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
- Kare zamanlaması (issue #1'deki 60 fps bildirimi): `debug.intelxefb_pacing`, `IntelXeFB.kext`'in vblank iş
  parçacığını neyin yönettiğini (vblank kesmesi, bir yoklama zamanlayıcısı ya da Değişken yenileme zamanlayıcısı), onun
  periyodunu ve son uyanmadan beri kareleri, kesmeleri, iş parçacığının çalışmalarını, vblank istemcisi başına
  çağrıları ve macOS'a verilen VBL çarpanını söylüyor; `debug.nmxaccel_present_us` (`NMXAccel.kext`) sunulan bir karenin
  her aşamasını mikrosaniye olarak veriyor (sayı, ortalama, en yüksek; herhangi bir yazma sıfırlar). Tanılama raporu
  ikisini, vblank kaçırma sayaçlarını ve ısıl durumu (`pmset -g therm`) topluyor. İkisi de karelerin zamanlamasını
  değiştirmiyor. Host testleri `kernel/IntelXeFB/tests/pacing_test.cpp` ve
  `nullmoth/kexts/NVRM/accel/tests/nmx_present_stats_test.cpp`.
- Değişken yenileme: `debug.intelxefb_vrr_window` (0, varsayılan: VRR çalışırken modun penceresi; 1: CoreDisplay'in en
  uzun karesi yalnızca VMAX'a; 2: 0.1.8'e kadarki davranış). VRR'si zorla açılmış sabit bir mod kadans düzenleyicisini
  koruyor. `sudo sysctl -n debug.intelxefb_vrrinfo` politikayla ve CoreDisplay'in son istediği pencereyle bitiyor;
  `kernel/IntelXeFB/scripts/vrrlog.py` VRR log halkasını çözüyor. Host testi
  `kernel/IntelXeFB/tests/vrrwindow_test.cpp`; ayrıntılar `kernel/README.md` içinde.
- Rapor toplayıcısı 4. sürümde: sürücünün sayaçları ilk önce, tek bir süreçte, değer başına 2 saniyelik sınırla
  okunuyor (cevap vermeyen bir değer `# name: no answer within 2 s` olarak işaretlenip "Not collected" altında
  listeleniyor); `XE_REPORT_QUIET=1` ile kare örneğini işaretliyor (`== quiet: frame sample` / `== quiet end`). Dosyalar
  ve biçim aynı.
- Doğrudan gönderim (`debug.intelxe.direct`, varsayılan olarak açık): işin video belleğine yazılan batch'i ve
  tanımlayıcıları artık posta kutusu işi bırakmadan önce görünür kılınıyor (Linux'un taşıma semaforundaki gibi önce bir
  aygıt yazma bariyeri); önceden yalnızca sistem belleğindeki posta kutusu boşaltılıyordu. Buna bağlanan bir hata
  görülmedi.
- nullmoth 3.0/3.1: neyin alınıp neyin dışarıda bırakıldığı ve eklentinin istisna fırlatmayan yol dönüşümü
  (`nvmtl_fspath.h`, host testi `user/tests/plugin/fspath_check.m`) `nullmoth/CHANGES.md` içinde.
- Küçük bir GPU işinin tamamlanma gecikmesi (hepsi varsayılan olarak kapalı, A/B testleri için; B580'de henüz
  çalışmadı): `-intelxe_irqfilter` boot-arg'ı ya da NVRAM `intelxe-irqfilter=1`, `IntelXe.kext`'in kesmesine bir
  filtre kesme kaynağı veriyor (varsayılan, 0.1.7'nin düz kaynağı olarak kalıyor; `-intelxe_noirqfilter` ikisinden de
  önce gelir); `debug.intelxe.irq_wake=1` ancak o zaman bekleyenleri iş döngüsünden önce, kesme filtresinden
  uyandırıyor (filtre kaynağı yoksa hiçbir şey yapmıyor ve log bunu söylüyor); `debug.intelxe.sync_spin_us=N` (en çok
  1000) uyuyacak bir syncobj beklemesinin önce N us'ye kadar fence'lerini yoklamasını sağlıyor;
  `debug.intelxe.waitlat_stats` kesme kaynağını gösteriyor ve ikisini de sayıyor. Metal sürücüsünde
  `NVMTL_FENCE_RESET_LATE=1` bir komut tamponunun fence'ini tamamlanması duyurulduktan sonra sıfırlıyor,
  `NVMTL_DONE_SPIN_US=N` de `waitUntilCompleted`'ın uyumadan önce N us'ye kadar yoklamasını sağlıyor. Tanılama raporu
  çekirdeğin değerlerini topluyor. Host testi `kernel/IntelXe/tests/waitlat_test.cpp`;
  `user/tests/metal/mtl_lat.m gbsync` cihazda ölçüyor.
- Sunulan bir karenin sabit maliyeti (hepsi varsayılan olarak kapalı; B580'de henüz çalışmadı):
  `debug.intelxefb_flip_first=1` yoldaki flip'i vblank istemcileri çağrılmadan önce tamamlıyor;
  `debug.nmxaccel_finish_direct=1` (ya da `nmxfindirect=1` boot-arg'ı / NVRAM `nmx-finish-direct=1`) arkasında sırada
  kare olmayan bir kareyi işçinin uyanmasını beklemeden vblank iş parçacığında bitiriyor
  (`debug.nmxaccel_finish_direct_frames` bunları sayıyor); `debug.intelxe.l2flush_fw=1` bir flip'ten önceki L2
  boşaltması için Linux'taki gibi yalnızca GT forcewake alanını alıyor; `debug.intelxe.l2flush_us` bu boşaltmanın
  süresini ölçüyor. Tanılama raporu bunları topluyor. Host testleri `kernel/IntelXe/tests/l2flush_test.cpp` ve
  `nullmoth/kexts/NVRM/accel/tests/nmx_finish_route_test.cpp`; ayrıntılar `kernel/README.md` içinde.
- Ölçeklenmiş ekran modları (issue #10), varsayılan olarak kapalı ve henüz hiçbir panelde denenmedi:
  `intelxefb_gpuscale=1` boot-arg'ı ya da NVRAM `intelxefb-gpuscale=1` ile (açılışta okunur;
  `debug.intelxefb_gpuscale` gösterir) panelden küçük ve panelle aynı en-boy oranındaki bir sürücü modu, HiDPI modları
  gibi GPU'da ölçeklenen bir mod olarak sunuluyor: WindowServer onu ölçekliyor, ekran düzlemi panelin boyutunda
  kalıyor. İkinci bir anahtar, `debug.intelxefb_scaler_late_detach=1` (ya da `intelxefb_scaler_late_detach=1`
  boot-arg'ı), bir mod değişikliği düzlem ölçekleyicisini kapattığında onu Linux'taki gibi düzlem etkinleştirildikten
  sonra ayırıyor; varsayılan olarak 0.1.7'deki gibi önce ayrılıyor. `intelxefb_gpuscale=1` her zaman Linux sırasını
  kullanıyor. Host testi `kernel/IntelXeFB/tests/scale_test.cpp`.
- Ölçülüp olduğu gibi bırakılanlar: GuC düşük gecikme ipucu varsayılan olarak kapalı kalıyor, `ANV_UFENCE` isteğe bağlı
  kalıyor (ikisi de 0.1.7'nin yığınında Geekbench 7 OpenCL'i değiştirmedi); Zink'in descriptor buffer'ları ile
  descriptor set'leri ANV'de artık aynı maliyette (`docs/design/DESIGN-zink-gpu-gap.md`, 7. bölüm).
- GGTT yazmaları (Linux'la aynı, varsayılan olarak açık; B580'de henüz çalışmadı): BMG-G21'de (grafik 20.01)
  Wa_22019338487, Linux'un `xe_ggtt.c`'si gibi: işlemcinin her 1100 GGTT girdisi yazmasından sonra `IntelXe.kext`
  birincil GT'nin `GMD_ID`'sine boş bir yazma yapıyor; böylece GPU yenilerini almadan önce girdi yazmalarını
  tamamlıyor. `IntelXeFB.kext`'in girdileri de aynı sayaçta sayılıyor. `debug.intelxe.ggtt_wa=0` (ya da
  `-intelxe_noggttwa` boot-arg'ı) A/B testleri için kapatır; `debug.intelxe.stats` yazmaları sayar. Host testi
  `kernel/IntelXe/tests/ggttwa_test.cpp`; ayrıntılar `kernel/README.md`'de.

### Bilinen sorunlar

- **Bu sürüm B580'de paket olarak:** TODO (sürüm adayı koşusu). Kamera önizlemesi, Metal 4, gecikme, sunum yolu,
  ölçeklenmiş mod, GGTT, örtük eşitleme ve Safari'de video çözme değişiklikleri B580'de henüz çalışmadı.
- **Safari açıkken daha seyrek bir GPU hatası hâlâ açık:** 17 Kasım'da sürüm adayının çekirdek sürücüsü, Safari
  açıkken Geekbench 7 OpenCL sırasında başka bir uygulamanın işinde yine `MEMORY_CAT_ERROR`'lar aldı, bazıları bir GPU
  sıfırlamasıyla: yaklaşık 45 koşunun 4'ünde (0.1.7: 6 koşunun 5'i). Yukarıda düzeltilen hatanın örüntüsüne uymuyor
  (hemen önceki mikrosaniyelerde bir geçersizleme yok); olası nedenleri deneniyor. Geekbench'in kendisi normal bitip skor verdi.
  Bir `MEMORY_CAT_ERROR` görürseniz lütfen IntelXe Manager'dan rapor gönderin.
- **HiDPI modları açıkken yeniden başlattıktan sonraki ilk saniyeler:** yaklaşık 10 saniye boyunca ekranın sol üst
  çeyreğinde duvar kağıdının yarım boyutlu bir kopyası görünüyor; macOS masaüstünü varsayılan 1280x720 boyutunda
  başlatıyor, sizin boyutunuzu ancak oturum açıldıktan sonra uyguluyor. Ekran ayarında bunu değiştiren bir şey yok;
  HiDPI boyutu kullanmıyorsanız modları kapatın.
- **Değişken yenileme: bir düzeltme var, B580'de henüz doğrulanmadı.** 0.1.7 ve öncesinde Sistem Ayarları > Ekranlar >
  Yenileme hızı'nda *Değişken* seçiliyken masaüstü saniyede 40-50 kareye, hatta daha aşağıya düşebiliyordu (B580'de
  IntelXe Manager'ın akıcılık testi: Değişken'de 4-49 fps, sabit 180 Hz'te 179,9). Bu sürüm Değişken yenileme
  penceresinin tutuluş biçimini değiştiriyor (Düzeltilenler, yukarıda), ama henüz cihazda çalışmadı. Değişken hâlâ
  takılıyorsa sabit bir yenileme hızı seçin ve lütfen rapor gönderin; `sudo sysctl debug.intelxefb_vrr_window=2` eski
  davranışı bir sonraki yeniden başlatmaya kadar geri getirir.
- **4K bir panelde ölçeklenmiş 2560x1440 mod görüntüyü bozuyor** (issue #10, 0.1.4'ten beri); bildirenin tanılama
  verilerini bekliyoruz. Bir anahtarın arkasında, henüz hiçbir panelde denenmemiş bir düzeltme adayı var:
  `sudo nvram intelxefb-gpuscale=1` ve yeniden başlatma, WindowServer'ın bu modları GPU'da ölçeklemesini sağlıyor
  (Geliştiriciler için); `sudo nvram -d intelxefb-gpuscale` geri alır. Bunun dışında panelin kendi modunu ya da başka bir
  ölçeklenmiş modu kullanın.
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
  tarama belleğiyle açılmadı; Windows uygulamasının kod imzası yok; B570 bir kullanıcının bildirdiğine göre
  çalışıyor (issue #1, Ryzen 5 5600 + B550), biz test etmedik; Pro B60 ve Pro B50 test edilmedi;
  DisplayPort'ta tek monitör; Safari, Intel GPU'larda WebGPU `timestamp-query` sunmuyor.

### Teşekkürler

- 0.1.7'yi test edip issue #8 ve #9 düzeltmelerini doğruladığı için `@mydogbro-beep`'e.
- HybridPM'in Lunar Lake desteği (PR #13) ve Safari'de donanımla video çözme, örtük eşitleme tablosu ve fetch sırası
  hızlı yolu (PR #16) için `@yuanshuai2017`'ye.
- Her sürümde olduğu gibi: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` ve i915, Mesa, FFmpeg,
  Emil J. Tywoniak'ın Xe2 VDEnc çalışması ve Lilu (acidanthera); README'ye bakın.
