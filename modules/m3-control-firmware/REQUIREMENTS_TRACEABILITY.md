# M3 gereksinim izlenebilirliği

Ölçütler [proje dokümanı §6.3–6.6, özellikle s. 25–26](../../docs/project-documentation/Ultrasonik_Project_and_Module_Documentation.pdf#page=25) esas alınarak eşleştirildi. **Native** kanıt ortak C çekirdeğinden, **sanal** kanıt aynı çekirdeğin sanal kart ve stand-in girdileriyle çalışmasından gelir. **ESP32 HIL** gerçek kontrol kartını ve seri/ağ bağlantılarını kullanır, top ve blower modelde kalır. **Rig** gerçek top ve tesisattır.

## Kanıtlar

- **W** · Son manuel Windows yazılım koşusu (1 Aralık 2026, 21:51; `9f0082e` tabanlı yerel değişiklikli çalışma ağacı): 2 firmware derlemesi, 112 native C testi, 25 Python testi ve 24 Verification Center testi geçti. Yerel rapor: `reports/generated/report_windows_2026-12-01_21-51-20_d29e477b.md`; JSON aynı adla `.json` uzantılı. Sayılar son terminal çıktısına dayanır.
- **S** · Son manuel güvenlik serisi: 110/110 koşunun tüm gösterilen kontrolleri PASS. Yerel JSON: `reports/generated/verification_safety_virtual_2026-12-01_21-52-16_1ad86876.json`.
- **P** · Son manuel performans serisi: 10/10 koşunun tüm gösterilen kontrolleri PASS. Yerel JSON: `reports/generated/verification_performance_virtual_2026-12-01_21-54-49_ce224bd5.json`.
- **P0** · Faz 2 performans kaydı (tarihsel yerel ölçümler): `reports/generated/verification_performance_virtual_2026-12-01_21-30-45_105c38ff.md`. CSV'den daha önce çıkarıldığı bildirilen azami mutlak sapmalar son manuel koşunun ölçümleri olarak sunulmaz.
- **A** · Bu denetimde hedefli [FSM JUnit](reports/generated/audit_fsm.xml) 14/14, [height gate JUnit](reports/generated/audit_height_gate.xml) 8/8, Verification Center testleri 24/24 ve [kesintili 600 s sanal zamanlama koşusu](reports/generated/audit_r34_virtual_bfd0a91b/results.json) geçti. Tam manuel regresyon daha sonra W/S/P ile çalıştırıldı.
- **B** · [28 Kasım ESP32 HIL](reports/2026-11-28_board/README.md), firmware `1f040fb`. Tarihsel fiziksel kart kanıtıdır.
- **L** · [27 Kasım Windows/WSL2 sonuçları](reports/2026-11-27_a95e142/README.md), `a95e142`. [M3 CI](../../.github/workflows/m3-control-firmware.yml) Windows/Linux matrisini tanımlar. Matris tanımı güncel CI sonucu yerine geçmez.

`reports/generated/` kanıtları bu çalışma alanında yereldir ve Git tarafından takip edilmez. Yerel dosya yolları GitHub üzerinde çalışan bağlantılar değildir. Son manuel konsol çıktısı incelendi; ilgili ham JSON/CSV dosyaları bu dokümantasyon incelemesinde bağımsız olarak yeniden hesaplanmadı. Yeni koşular kendi JSON, CSV ve rapor yollarını üretir. Son commit üzerinde CI çıktısı veya sürümlenmiş kanıt özeti ayrıca saklanmalıdır.

**Durumların anlamı:** Native/sanal PASS yalnız o doğrulama katmanını ifade eder. T3.x içinde istenen güncel fiziksel HIL tamamlanmadıkça tam kabul iddia edilmez. R3.11 zaman başlangıcı için ayrıca yorum onayı gerekir.

## R3.1–R3.13

| ID | Kabul ölçütü | Uygulama ve test referansı | Kanıt ve durum |
|---|---|---|---|
| R3.1 | Elle hesaplanan PID değerlerine %0,1 toleransla uyum. Değişken/geçersiz dt, anti-windup, çıkış ve hız sınırı, kazanç geçişi. | `m3_pid.c` · [test_pid](tests/native/test_pid/test_main.c) | **Native geçti (W).** |
| R3.2 | Geçiş tablosu ve ret nedenleri. Fault'tan çıkmak için Reset ve M1 armed, çalışmak için ayrıca Start. | `m3_fsm.c` · [test_fsm](tests/native/test_fsm/test_main.c) · [canlı operatör regresyonu](tests/python/test_hil_virtual.py) | **Native ve sanal geçti (W/S/A).** A ayrıca Launch sırasında Stop, game hit ve dört arıza nedeni ile Idle'da eksik `fan_state` ret nedenini denetler. Güncel kartta HIL bekliyor. |
| R3.3 | Wi-Fi trafiğiyle 600 s, her yeni yükseklikten `fan_cmd` yazımına ≤5 ms ve kayıp yok. | `src/firmware/main.cpp` sayaçları · [r33_latency](standins/hil/run_board_hil.py) | **Güncel ESP32 bekliyor.** B'de 2,08 ms azami, 35.997 kullanılmış yükseklik, sıfır kayıp. A'da kısa/boş/yüksüz kanıtı reddeden yazılım kontrolleri geçti. |
| R3.4 | Nominal 10 ms yayın. T3.4'te 600 s boyunca, yükseklik akışı kesildiğinde de aralık ≤12 ms ve her sıra farkı +1. | `m3_ctrl.c` · `test_R3_4_fan_cmd_every_10ms_with_new_sequence` · [performans `timing` koşusu](verification_ui/verification.py) | **Native ve sanal geçti (W/A).** A ve P koşularında kamera kesintili 600 s testte 71.983 çerçeve, azami yaklaşık 10 ms, sıra/CRC hatası sıfır. Bu yaklaşık 120 komut/s ortalamadır; kabul ölçütü tam 100 komut/s değil, en uzun aralık ve ardışık sıra numarasıdır. Fiziksel seri bağlantı kanıtı değildir. Güncel fiziksel UART zamanlaması bekliyor. B yalnızca toplam çerçeve hızını gösterir. |
| R3.5 | Kamera kesilmesi, bridged-only ve tekrar için 20'şer koşu. Son geçerli ölçümden ≤200 ms içinde Fault ve sıfır/devre dışı çıkış. Yeni M2 oturumu kabul edilir, Fault Reset'e kadar kalır. | `m3_height_gate.c`, `m3_ctrl.c` · [test_height_gate](tests/native/test_height_gate/test_main.c) · `camera_loss`, `bridged_only`, `repeated_frame`, `m2_restart` | **Native ve sanal geçti (W/S/A).** S'de her senaryo 20/20, son geçerli yükseklikten azami 200 ms. Fiziksel enerji kesme M1/entegrasyon kapsamıdır. |
| R3.6 | Filtreli yükseklik geçersizse ham değerle devam, komut hız sınırını aşmaz. Ardışık 10 bridged çerçevenin yalnızca ilk 5'i kullanılır. | `m3_height_gate.c` · `test_R3_6_filtered_height_lost_during_hold_control_continues` · `test_R3_6_only_five_bridged_in_a_row_used` | **Native geçti (W/A).** A ilk beşin kabulünü ve son beşin reddini tek tek doğrular. Bridged-only timeout sanal S'de geçti. Güncel fiziksel HIL bekliyor. |
| R3.7 | 150 ms'ye kadar rastgele ağ gecikmesinde oynatılan hedef yollanan dalgadan en çok 5 mm sapar. | `m3_target_buffer.c` · [test_target_buffer](tests/native/test_target_buffer/test_target_buffer.c) · sanal `targets` | **Native ve sanal geçti (W/P).** P azami hedef hatası 2,11 mm. Güncel Wi-Fi HIL bekliyor. |
| R3.8 | Üç yükseklik ve 300→500 mm adımı. Ortalama hata ≤20 mm, salınım ±30 mm içinde, taşma <50 mm, ±20 mm bandına yerleşme ≤4 s. | [test_ctrl](tests/native/test_ctrl/test_main.c), `test_R3_8_three_heights_and_step` · `hold_300/500/700` ve `step` | **Native ve sanal geçti (W/P).** P adımı 39,95 mm ve 3,453 s. P adım ortalama hatası 2,016 mm, P2P 14,40 mm; üç hold koşusunun ortalama hatası 0,178–0,189 mm. P0 için daha önce bildirilen CSV azami mutlak sapmaları hold 0,8 mm, adım 14,0 mm; güncel P için bu değerler ham CSV üzerinden ayrıca doğrulanmalı. Otomatik P2P ≤30 mm kontrolü belgede istenen ±30 mm mutlak sapma ölçümüyle aynı değildir. |
| R3.9 | Model katsayıları ±%30, 5 mm gürültü ve %5 düşüş. Ortalama hata ≤30 mm ve salınım ±50 mm içinde. | `test_R3_9_gains_robust_to_30pct_model_error_noise_and_drops` · sanal `hold_bad_data` ve `robustness_*` | **Native ve sanal geçti (W/P).** Native 27 bağımsız katsayı kombinasyonu × 3 yükseklik, kütle sabit. P’nin üç ortak model ölçeğinde en büyük ortalama 2,47 mm, en büyük P2P 16,05 mm. P0 için daha önce bildirilen CSV azami mutlak sapması 8,6 mm; güncel P için ham CSV üzerinden ayrıca doğrulanmalı. Otomatik P2P ≤50 mm kontrolü ±50 mm mutlak sapma ölçümüyle aynı değildir. Bağımsız katsayı köşeleri native katmanda sınanmıştır, fiziksel HIL kanıtı değildir. |
| R3.10 | Geçersiz ve güvenlik limitini değiştiren komutlar nedenli ret alır. Game mesajı yalnızca game modunda etkili olur. | `m3_command.c`, `m3_cmd_check.c`, `m3_net.c` · [test_command](tests/native/test_command/test_command.c), [test_net](tests/native/test_net/test_net.c), sanal `commands` ve oyun çerçevesi testi | **Native ve sanal geçti (W/P).** Gerçek Game UART ve paylaşılan protokol entegrasyonu bekliyor. |
| R3.11 | M1 fault, E-stop ve `fan_state` kaybı için 10'ar koşuda ≤100 ms. Takılmada 3,5 s içinde yalnız uyarı, üstte sabit tutuşta uyarı yok. | `m3_stuck.c` · [test_stuck](tests/native/test_stuck/test_stuck.c), `test_ctrl` ve sanal fault serisi | **Kısmi kabul:** Native ve sanal arıza testleri ile koşullu stuck-warning testleri geçti (W/S). Takılma süresi ekip yorumuyla tüm koşullar (özellikle ≥%90 istenen RPM) sağlandığında başlar. T3.11b için ilk takılma anından itibaren 3,5 s gösterilmedi; zaman başlangıcı öğretim elemanı/ekip ile netleştirilmelidir. B'deki 100,1 ms katı sınırı aşar. Güncel ESP32 HIL bekliyor. |
| R3.12 | Gerçek top üç yükseklikte 60'ar s. Hedef yaklaşık 20 mm ve ±30 mm. Kabul tabanı 30 mm ve ±50 mm. | Rig ölçümü | **Çalıştırılmadı.** Rig ve ölçüm kaydı bekleniyor. |
| R3.13 | Windows ve Linux'ta temiz klondan tek komutla firmware, native ve kapalı çevrim testleri ve rapor. HIL ve CI iki platformda çalışır. | [run_all.py](tests/run_all.py) · [M3 CI](../../.github/workflows/m3-control-firmware.yml) | **Kısmi.** Mevcut yerel Windows çalışma ağacı W’de geçti (112 C, 25 Python, iki firmware hedefi). L eski Windows/Linux kanıtıdır. Güncel temiz klon ve iki platformlu CI bekliyor. |

## Son manuel ölçüm özeti (1 Aralık 2026)

| Ölçüm | Sanal sonuç | Sınır / açıklama |
|---|---:|---|
| R3.5 yükseklik kaybı, bridged, repeated frame, M2 restart | 200 ms | Son geçerli yükseklikten, ≤200 ms |
| R3.11 fan_state kaybı | 100 ms | Son geçerli fan_state’den, ≤100 ms |
| R3.11 M1 fault / E-stop | 0 ms | Sanal zaman adımı; fiziksel tepki süresi değildir |
| R3.7 hedef oynatma hatası | 2,110 mm | ≤5 mm |
| R3.8 adım taşması | 39,948 mm | <50 mm |
| R3.8 adım yerleşme | 3,453 s | ≤4 s |
| R3.4 azami fan_cmd aralığı | yaklaşık 10 ms | ≤12 ms, sıra ve CRC hatası 0 |

Sınırda kalan 200 ms / 100 ms sonuçları fiziksel kartta ayrıca doğrulanacaktır. Bu özet terminalde bildirilen ölçümleri aktarır, ham dosyaların yerini tutmaz.

## Denetim düzeltmeleri

- Fiziksel HIL'de kalmış 110 ms `fan_state` toleransı 100 ms oldu. Karar ham seri gözlem süresini kullanır ve beklenen Fault nedeni, sıfır komut, yeniden etkinleşmeme ve Fault öncesi Run kanıtı ister. R3.3 kontrolleri asgari 600 s, gönderilen ağ yükü ve kullanılan yükseklik kanıtını da ister.
- T3.4'ün mevcut 600 s sanal koşusuna kamera kesintisi ve kayıtlı güvenlik tepkisi eklendi. Launch geçişleri ve bridged çerçevelerin sırası için hedefli test kapsamı eklendi. `hold_bad_data` gereksinim görünümünde yalnız R3.9'a bağlandı.
- Aynı `.venv` içinden `C:\MinGW\bin\gcc.exe --version` Codex sandbox'ında `WinError 623`, sandbox dışında MinGW GCC 6.3.0 ve çıkış kodu 0 verdi. Bu Windows kurulumunda hata sandbox bağlamında tekrarlandı. GCC ve Windows güvenlik ayarları değiştirilmedi.

## Son manuel regresyon (normal Windows PowerShell)

```powershell
Set-Location 'C:\Projelerim\Ultrasonik\modules\m3-control-firmware'
$M3Python = '.\.venv\Scripts\python.exe'
Get-Command gcc
& $M3Python -c "import subprocess; subprocess.run(['gcc', '--version'], check=True)"
& $M3Python -m compileall -q verification_ui standins tests
& $M3Python -m unittest discover -s verification_ui -p 'test_*.py'
& $M3Python tests/run_all.py
& $M3Python verification_ui/verification.py safety .pio/vboard/vboard.exe
& $M3Python verification_ui/verification.py performance .pio/vboard/vboard.exe
```

Her test komutundan sonra `$LASTEXITCODE` değerini kontrol edin. Sanal seriler, `tests/run_all.py` tarafından derlenen kartı kullanır. GUI provası için `& $M3Python .\verification_ui\app.py` komutuyla **Virtual board** seçin.
