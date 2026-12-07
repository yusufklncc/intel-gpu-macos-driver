Bir düzeltme sürümü: **0.1.7'nin GPU hatası (OpenCL ve hesaplama işlerinde `MEMORY_CAT_ERROR`) düzeltildi**,
**Değişken yenileme panelin tam hızında çalışıyor**, yoğun bulanıklık akıcı, açılışta kapalı olan bir monitör en yüksek
yenileme hızını alıyor, Memoji seçici, kilit ekranı ve Spotlight artık çökmüyor, B550 ve diğer AMD anakartlar da
SSDT-ARCOFF'larını alıyor. Güncellerken EFI'deki `IntelXe.kext`'i değiştirin.

Arc B580'de macOS 26.7.1 Tahoe ile denendi (6-7 Aralık): GPU hatası ve Değişken yenileme düzeltmeleri, kamera
biçimleri, Safari ve Chrome'da video ve GPU hızlandırması, uyku ve uyanma, tanılama raporu, `efi.sh` durumu ve PR #16'nın
değişiklikleri.

> [!WARNING]
> Deneysel. Tek bir makinede, tek bir kartla (Arc B580) test edildi; Arc B570 bir kullanıcının bildirdiğine göre
> çalışıyor (#1); Pro B60 ve Pro B50 destekleniyor ama test edilmedi. Apple imzası yok; SIP'in ve AMFI'nin
> gevşetilmesi ve OpenCore gerekir. Kurmadan önce çalışan bir EFI'yi USB bellekte hazır tutun.

> [!NOTE]
> Yapay zekâ desteğiyle geliştirildi: kodu, her derlemeyi gerçek donanımda test eden proje sahibinin yönetiminde
> Anthropic'in Claude Opus 5.5 modeli (High çaba düzeyi) yazdı.

### Kurulum ve yükseltme

| Dosya | Ne için |
|---|---|
| `intel-gpu-macos-driver-0.1.8-tahoe.zip` | macOS 26 Tahoe |
| `intel-gpu-macos-driver-0.1.8-sequoia.zip` | macOS 15 Sequoia (aynı kaynaklar; Sequoia'da yeniden denenmedi) |
| `intel-gpu-macos-driver-0.1.8-efi.zip` | OpenCore parçaları: `IntelXe.kext`, `SSDT-ARCOFF`, `HybridPM.kext` (isteğe bağlı), `IntelXe-EFI.ps1`, `efi-rules.json` |
| `IntelXe-Manager-0.1.8.zip` | macOS 15 ve sonrası için IntelXe Manager |
| `IntelXeManager-0.1.8-win-x64.zip` | Windows 10 ya da 11 (x64) için IntelXe Manager |
| `intel-gpu-macos-driver-0.1.8-zink-gl.zip`, `-vulkan.zip` | isteğe bağlı: Zink üzerinden OpenGL, Wine için Vulkan (0.1.5'in ikili dosyaları) |
| `xe-probe-stick-0.1.0.img.zip` | isteğe bağlı, deneysel: sürücünün henüz desteklemediği Intel GPU'lar için tarama belleği |

Sağlama toplamları: `intel-gpu-macos-driver-0.1.8.sha256`, `.sha256.sig` içinde imzalı; her paketteki `SOURCES.md`
bütün ikili dosyaları ve nereden geldiklerini listeliyor. Rehber: her macOS paketinde `README-INSTALL.tr.md` ve
[depoda](https://github.com/yusufklncc/intel-gpu-macos-driver/blob/v0.1.8/release/README-INSTALL.tr.md).

0.1.7'den:

1. Paketi kurun (uygulamada *v0.1.8 sürümünü indir*, sonra *Bu paketi kur*; ya da `sudo ./install.sh --apply`).
2. Yeniden başlatmadan önce **EFI'deki `IntelXe.kext`'i değiştirin** (uygulamanın EFI sayfası, `sudo ./efi.sh --apply`,
   Windows için IntelXe Manager ya da `IntelXe-EFI.ps1`). GPU hatası düzeltmesi ve bulanıklık takviyesi onun içinde.
   Aynı adım `HybridPM.kext`'i günceller ve eksik olduğu yerde üç seviyeli `SSDT-ARCOFF`'u ekler.
3. Safari için sistem birimi kopyasını kullanıyorsanız bu paketinkini de kurun (uygulamanın Sürücü sayfası, *Safari ve
   WebKit*; ya da `sudo ./system-volume/ssv-install.sh --apply`).
4. Yeniden başlatın.

0.1.6'dan geliyorsanız 0.1.7'nin 5. adımını da uygulayın (simge önbelleklerini bir kez temizlemek). Daha eski
sürümlerden geliyorsanız aradaki notları okuyun; 0.1.4 ya da öncesinden geliyorsanız önce rehberin yükseltme bölümünü
izleyin.

### Düzeltmeler
- OpenCL ve Metal hesaplama işlerinde GPU hataları (`MEMORY_CAT_ERROR`), 0.1.7'nin bilinen sorunu: bir hesaplama işi,
  sürekli çizim yapan bir uygulama (WindowServer, bir tarayıcı) için işinin ortasında durdurulup kenara alınıyordu.
  Geekbench 7 OpenCL, açılıştan sonraki ilk koşusunda yaklaşık 10 açılışın 9'unda, çoğu zaman hareketli bir sayfa
  açıkken hataya düşüyordu. Hesaplama işleri artık yalnızca komutların arasında kenara alınıyor, GPU belleğini bırakmak
  da artık başka uygulamaların işini durdurmuyor: 12 açılışta 0 hata, Safari açıkken de hiç yok; Geekbench sırasında
  masaüstü 180 fps'te kalıyor, skorlar değişmedi (OpenCL 90 448, Metal 96 956).
- Değişken yenileme: panel 180 Hz'te çalışırken uygulamalar IntelXe Manager'ın akıcılık testinde 20-54 fps görüyordu
  (0.1.7'de de): sürücünün kare zamanlama damgaları, macOS'un gösterilen kareleri eşleştirmesini şaşırtıyordu. Zamanlama
  artık Apple'ın sürücülerindeki gibi her karenin tamamlanmasıyla birlikte gidiyor: 180 fps, 913 karenin 0'ı gecikmeli.
- Arka planı yoğun bulanık sayfalar kare kaçırıyordu: GPU saat takviyesi artık kareler kaçtıkça kademe kademe artıyor
  (böyle bir sayfada 180 Hz'te yaklaşık 90'dan 173-177 fps'e; video ve boşta duran masaüstü değişmedi).
- Açılışta kapalı ya da bekleme modunda olan bir monitör 165 Hz'te ve Değişken yenileme olmadan kalıyordu; modları
  artık monitör uyandığında, yeniden başlatmadan yeniden okunuyor.
- Memoji seçici ve kilit ekranı Apple'ın VFX'inde çöküyordu (çeviricinin derleyemediği ışın izleme kernel'leri);
  Spotlight, dosya sisteminde karşılığı olmayan bir shader önbelleği adında çöküyordu (#1). nullmoth 3.0/3.1'den ayrıca:
  Sistem Ayarları > Ekranlar daha hızlı açılıyor, masaüstü ve video WindowServer'a daha az yük getiriyor, çok örnekli
  bir görüntüye tampon kopyası artık reddediliyor, reddedilen bir aygıt da GPU'ları listeleyen uygulamayı artık
  çökertmiyor.
- Metal ile çizilen kamera önizlemeleri siyah kalıyordu: 4:2:2 kamera biçimleri destekleniyor
  (`/Library/GPUBundles/nvmtl/nvrm610.conf` içindeki `NVMTL_YUV422=0` kapatır).
- Chrome, Edge ve diğer Chromium 157+ tarayıcılarda yeni GPU sandbox'ları yüzünden GPU hızlandırması yoktu (#11).
- Çok pencere açıkken arkadaki hareketli Electron ve Chromium pencereleri titriyordu: bir karenin okuduğu her yüzey,
  yalnızca ilk 8'i değil, artık uygulamasının çizimini bekliyor (PR #16, `@yuanshuai2017`).
- ACPI'si yalnızca PCIe kök portunu adlandıran B550 ve diğer anakartlarda `SSDT-ARCOFF` yoktu: `efi.sh`,
  `IntelXe-EFI.ps1` ve IntelXe Manager artık üç seviyeli bir tablo hazırlıyor (#1). Rehber, Sistem Bilgisi'nin GPU
  için gösterdiği "Gen1 x1"i açıklıyor.
- Linux'un bu GPU'ya uyguladığı ama sürücüde eksik olan geçici çözümler artık uygulanıyor (GPU bellek tablosu yazmaları,
  bir GPU sıfırlamasından sonraki çizim durumu, bir uyku adımı, ikinci ekran hattının gücü);
  `docs/design/DESIGN-wa-audit.md`'ye bakın.
- IntelXe Manager, `ssv-install.sh --check` ve rapor, macOS'un yalnızca açmadığı bir sistem birimi kopyasına "bir macOS
  güncellemesi kaldırdı" diyordu; artık kopyayı yeniden kurmayı istiyorlar. Bir kurulum ya da yükseltme yeniden
  başlatmayı beklerken `--check` RESTART diyor (çıkış kodu 6) (#11).
- Tanılama raporu neredeyse her adımı "zaman aşımı" sayıyor ve sürücü sayaçlarının çoğunu kaybediyordu (0.1.4-0.1.7);
  artık yaklaşık 12 saniye sürüyor ve IntelXe Manager'ın kendi dönen göstergesi masaüstünün yeniden çizimi sayılmıyor.
- Windows için IntelXe Manager bulduğu her karta (bir Pro B50 dahil) B570 diyordu; artık doğru kartın adını söylüyor.

### Yeni
- Metal sürücüsünde CoreAnimation'ın ızgaraları, glifleri ve bulanıklık karoları için kare başına daha az CPU:
  framebuffer fetch örtüşme denetimleri 5 ile 15 kat hızlı (PR #16, `@yuanshuai2017`).
- `HybridPM.kext` Lunar Lake'i (Core Ultra 200V) destekliyor (PR #13, `@yuanshuai2017`); EFI araçları onu Core Ultra
  200S masaüstü ve 200V işlemcilere ekliyor.
- AMD işlemciler ve sanal makineler (#15): AMD işlemci artık Windows uygulamasının EFI oluşturma dışındaki kurulum
  adımlarını engellemiyor; uygulama sanal makinede çalıştığını söylüyor; `efi.sh`, `SSDT-ARCOFF`'u bir sanal makineye
  geçirilmiş GPU'ya uyarlıyor. Rehberde yeni bir bölüm var: *AMD işlemciler ve sanal makineler*.
- IntelXe Manager'ın akıcılık testi, kaç karenin ekran zamanıyla döndüğünü de gösteriyor; böylece zamanı bildirilmeyen
  karelerden gelen düşük bir hız, panele hiç ulaşmayan karelerden ayırt ediliyor.

### Yeni, isteğe bağlı
- Sistem birimi kopyası üzerinden Safari'de donanımla video çözme (AV1 ve VP9; Apple'ın kod çözücüsünün çalışamadığı
  yerde H.264 ve HEVC): `sudo touch /Library/GPUBundles/nvmtl/intelxedec-webkit`, sonra Safari'yi yeniden başlatın.
  YouTube'da 4K VP9: Safari'nin GPU süreci %62'den %4 CPU'ya, 0 atlanan kare; 4K bir H.264 dosyası da oynuyor (PR #16,
  `@yuanshuai2017`).
- Ölçeklenmiş modlar (#10): `sudo nvram intelxefb-gpuscale=1` ve yeniden başlatma, panelden küçük sürücü modlarını
  WindowServer'ın GPU'da ölçeklemesini sağlıyor. 1440p bir panelde, widget'ların ve pencerelerin kaybolup yeniden
  göründüğü 1x 1920x1080 mod bununla kararlı; her 1x büyütme gibi biraz yumuşak görünüyor.
  `sudo nvram -d intelxefb-gpuscale` geri alır.
- Metal 4 katmanı (`NVMTL_METAL4=1`): commit geri bildirimi, derinlik ve stencil, komut tamponlarına bölünmüş geçişler,
  hızlandırma yapıları ve tensör kopyaları çalışıyor. B580'de henüz çalışmadı.

### Bilinen sorunlar
- **4K bir panelde ölçeklenmiş 2560x1440 mod görüntüyü bozuyor** (#10, 0.1.4'ten beri). `intelxefb-gpuscale=1`
  (yukarıda) 4K bir panelde henüz denenmedi. HiDPI bir "2560x1440 gibi görünür" modu 5120x2880'lik bir arka tampon
  istiyor; HiDPI modlarımız bunu henüz sunmuyor (4096x2304'te duruyorlar). O zamana kadar panelin kendi modunu ya da
  başka bir ölçeklenmiş modu kullanın.
- **HiDPI modları açıkken** yeniden başlattıktan sonra yaklaşık 10 saniye ekranın sol üst çeyreğinde duvar kağıdının
  yarım boyutlu bir kopyası görünüyor: macOS 1280x720'de başlıyor, sizin boyutunuzu oturum açıldıktan sonra uyguluyor.
  Kullanmıyorsanız modları kapatın.
- **3440x1440 bir panelde 4. aşama** (#7) henüz böyle bir panelde çalışmadı. Bir ekran görüntüsü eski bir kare
  gösterirse `/Library/GPUBundles/nvmtl/nvrm610.conf` içindeki `NVMTL_SCANOUT_READBACK=1` tam okumayı geri getirir;
  lütfen bildirin.
- **Geekbench'in Background Blur ve Super Resolution testleri** Windows'takinden düşük: küçük bir GPU işinin
  gidiş-dönüşü burada daha pahalı.
- 0.1.7'deki gibi: OpenCL, Geekbench 6'da 0.1.4'ün çekirdek sürücüsüne göre yaklaşık %3,5 daha yavaş; `ocvalidate`,
  `ResizeAppleGpuBars = 10` için uyarıyor (10'da bırakın); Windows için IntelXe Manager henüz gerçek bir EFI bölümünü
  değiştirmedi, onun yaptığı bir EFI, kurulum belleği ya da tarama belleğiyle henüz hiçbir bilgisayar açılmadı ve kod
  imzası yok; açılış korumasının durdurduğu bir açılış donanımda denenmedi; DisplayPort'ta tek monitör; Safari'de WebGPU
  `timestamp-query` yok.

### Tanılama
- Raporları IntelXe Manager'ın Rapor sayfasından gönderin. Rapor sürücünün sayaçlarını ilk önce okuyor (her biri için
  2 saniye sınır, cevap vermeyenleri listeliyor) ve yeni anahtarları topluyor: Değişken yenileme zamanlaması, hesaplama
  işlerinin kenara alınması (`debug.intelxe.gpgpu_preempt`, varsayılan 3), geçici çözümler, gecikme ve sunum yolu
  anahtarları.
- Değişken yenileme: `sudo sysctl debug.intelxefb_vrr_stamp=1 debug.nmxaccel_vrr_txn=0` karşılaştırma için eski
  zamanlamayı geri getirir; `debug.intelxefb_vrr_window` (varsayılan 0) kalıyor; `debug.intelxefb_vrrinfo` ve
  `kernel/IntelXeFB/scripts/vrrlog.py` panelin ne yaptığını gösteriyor.
- Kare zamanlaması: `debug.intelxefb_pacing` ve `debug.nmxaccel_present_us`; bulanıklık takviyesi:
  `debug.intelxe.disp_boost_*`; hotplug'da monitörün EDID'i: `debug.intelxefb_edidinfo`, `debug.intelxefb_hpdinfo`.
- A/B anahtarları, hepsi varsayılan olarak kapalı: küçük işlerin gecikmesi, sunum yolunun maliyeti, ölçekleyicinin geç
  ayrılması. Geçici çözümler ve GGTT sıralaması kapatılabiliyor (`debug.intelxe.wa_skip`, `debug.intelxe.ggtt_wa=0`).
  `kernel/README.md`'ye bakın.
- Kaynaktan derleme: `firmware/fetch.sh` varsayılan olarak linux-firmware'in 20261019 etiketini alıyor.

### Teşekkürler
- `@yuanshuai2017` (PR #13, PR #16) ve `@mydogbro-beep` (0.1.7'yi test ettiği, issue #8 ve #9 için).
- `@Char-Love` (issue #1: Spotlight çökmesinin raporu, B550 anakartın `SSDT-ARCOFF`'u, rapor betiğinin hataları),
  `@dobodu` (issue #15) ve `@mydogbro-beep` (issue #10 ve #11 için).
- Her sürümde olduğu gibi: nullmoth (NullMoth Systems), metal2vulkan (Anees Iqbal), Linux `xe` ve i915, Mesa, FFmpeg,
  Emil J. Tywoniak'ın Xe2 VDEnc çalışması ve Lilu (acidanthera); README'ye bakın.
