# AI_HANDOFF.md — GTA 6 Vice Trainer

> **Güncelleme Geçmişi:**
> - `2026-12-07`: İlk `AI_HANDOFF.md` dosyası oluşturuldu (commit `86bcd7d` sonrası).
> - `2026-12-07`: `v0.15.0` çıkışı, dışarı tıklayınca kapatma, açılışta sürüm gizleme (`be3d4c8`) ve `20.000` cüzdan/depo sınırı (`f5e71eb`) eklendi.

---

## 1. Proje Kimliği ve Amacı

- **Proje Adı:** GTA 6 Vice Trainer (`gta6-vice-trainer`)
- **Tek Cümlelik Özet:** GTA VI (Windows x64 — Xbox Scarlett build `1.0.2.1` / LARP, Darner, JustCity) için Türkçe ve İngilizce menülü, klavye/fare kısayollu ve otomatik güncelleyicili oyun içi trainer.
- **Detaylı Açıklama:**
  `gta6-vice-trainer`, GTA VI oyun sürecine DLL olarak enjekte edilen modüler bir trainer projesidir. Oyunculara oyun içi overlay panel (`F5`) üzerinden karakter sağlığı/yenilmezlik, aranma seviyesi, ekonomi (nakit, banka, ev içi depo), silah/cephane, araç çağırma/yakıt/nitro/hedefleme, ışınlanma, zaman/hava durumu ve ayarlar (dil, kısayollar, saydamlık, güncelleme) gibi özellikleri sunar.

  Proje üç ana katmandan oluşur: `sdk-input` (oyun bellek imzaları, hook'lar, D3D12/overlay host ve menü altyapısı — `gta6-mod-sdk.dll`), `cheat-source` (trainer menü mantığı, kategoriler ve eylemler — `GTA6ViceTrainer.dll`) ve `vice-reference` (oyun script fonksiyonlarını çağıran `PlayerVitals.dll`). Ayrıca `vitals-check` altında çevrimdışı birim/UI test hedefleri ve `scripts` altında derleme, imzalama, paketleme ve güncelleme betikleri bulunur.

- **Ana Kullanıcı Beklentisi:** Oyunda sorunsuz çalışan, Türkçe/İngilizce destekli, fare ve kısayollarla rahat yönetilen, oyunu bozmayan ve güvenilir şekilde derlenip `Larp\mods` klasörüne kurulabilen bir trainer.
- **Kritik Modüller:**
  - `sdk-input/src/game/`: Oyun içi RVA imzaları ve native/bellek manipülasyonu (`wallet.cpp`, `vehicles.cpp`, `weapons.cpp`, `god_mode.cpp`, `wanted.cpp`, `ammo.cpp`, `focus.cpp`, `core.cpp`).
  - `sdk-input/src/host.cpp` & `menu.cpp`: Mod host, overlay çizimi, girdi yakalama, dil ve kısayol yönetimi, otomatik güncelleme.
  - `cheat-source/src/mod.cpp`: Ana trainer menüsü, 6 kategori, aksiyon satırları ve kullanıcı ayarları.
  - `vice-reference/`: Script hook tabanlı yardımcılar (`PlayerVitals.dll`).
  - `vitals-check/`: Derleme sonrası otomatik çalıştırılan C++ testleri.

```mermaid
flowchart LR
    Game["game_scarlett_master.exe (LARP / Darner / JustCity)"] --> Host["gta6-mod-sdk.dll (sdk-input)"]
    Host --> Menu["GTA6ViceTrainer.dll (cheat-source)"]
    Host --> Vitals["PlayerVitals.dll (vice-reference)"]
    Menu --> GameAPI["victory_game_api (sdk-input/src/game)"]
    GameAPI --> Game
```

- **Teknoloji Yığını:**
  - C++20/MSVC (Visual Studio 2026 / Build Tools, MSBuild `18.6.3`)
  - CMake (`4.2+`), MinHook (`FetchContent`), DirectX 12 / Windows SDK (`10.0.28000.0`)
  - PowerShell (`pwsh` / Windows PowerShell) ve Python 3 (`scripts/package.py`, `scripts/next-version.py`)
- **Hedef Platform:** Windows x64 (`LARP`, `Darner`, `JustCity` başlatıcıları).
- **Dış Servis Bağımlılıkları:** GitHub Releases (`Efeumut0/gta6-vice-trainer`) üzerinden imzalı sürüm kontrolü ve indirme (`Update.ps1`, `ReleasePublicKey.xml`).

*Son güncelleme: 2026-12-07*

---

## 2. Dosya ve Klasör Yapısı

```text
gta6-vice-trainer/
├── cheat-source/              # Trainer menüsü ve aksiyonları (GTA6ViceTrainer.dll)
│   └── src/
│       ├── mod.cpp            # Ana menü, satırlar, geri çağırımlar, kısayol ID'leri
│       ├── extras_catalog.h
│       └── vehicle_names.h
├── sdk-input/                 # Mod SDK, oyun bellek API'si ve menü host (gta6-mod-sdk.dll)
│   ├── include/
│   │   └── victory_mod_sdk.h  # victory_game_api sözleşmesi
│   └── src/
│       ├── core / host / menu dosyaları (host.cpp, menu.cpp, trainer_english.inc, ...)
│       └── game/              # Oyun bellek/imza modülleri (wallet.cpp, vehicles.cpp, ...)
├── vice-reference/            # ViceHook tabanlı script köprüsü (PlayerVitals.dll)
├── vitals-check/              # Çevrimdışı C++ testleri (panel_test, menu_test, extras_test, vehicle_target_test)
├── scripts/                   # Derleme, paketleme, imzalama ve güncelleme betikleri
│   ├── build.ps1
│   ├── package.py
│   ├── Update.ps1
│   └── ReleasePublicKey.xml
├── build/                     # CMake/MSBuild çıktıları (gitignored)
├── dist/                      # Paketleme çıktıları
├── VERSION.txt                # Güncel sürüm numarası (0.14.7)
├── BUILDING.txt
├── RELEASE-NOTES.txt
└── README.md
```

### Kritik Dosyalar Tablosu

| Dosya Yolu | Açıklama | Öncelik |
|---|---|---|
| `sdk-input/include/victory_mod_sdk.h` | `victory_game_api` struct tanımı ve SDK arayüzü | Yüksek |
| `sdk-input/src/game/game.h` | İç oyun API bildirimleri | Yüksek |
| `sdk-input/src/game/core.cpp` | `game_api` tablosu ve modül bağlama | Yüksek |
| `sdk-input/src/game/wallet.cpp` | Nakit (`0x96F2DE61`), Banka (`0x545AA73A`/`0x3CC9BCDC`) ve Ev İçi Depo (`0xA1768710`) bakiye okuma/yazma ve HUD güncellemesi | Yüksek |
| `cheat-source/src/mod.cpp` | Trainer menü satırları, aksiyon geri çağırımları ve `home_binding_ids` | Yüksek |
| `sdk-input/src/trainer_english.inc` | Türkçe metinlerin İngilizce çeviri eşlemeleri | Orta |
| `scripts/build.ps1` | Tüm CMake/MSBuild hedeflerini derler ve 4 testi çalıştırır | Yüksek |
| `VERSION.txt` | Sürüm numarası (`0.14.7`) | Orta |

### Yeni Asistanın Okuma Sırası
1. `AI_HANDOFF.md` (bu dosya)
2. `VERSION.txt` ve `README.md`
3. `sdk-input/include/victory_mod_sdk.h`
4. `sdk-input/src/game/game.h` ve `sdk-input/src/game/core.cpp`
5. İlgili `sdk-input/src/game/*.cpp` modülü (ör. `wallet.cpp`)
6. `cheat-source/src/mod.cpp` ve `sdk-input/src/trainer_english.inc`

### Dokunulmaması ve Elle Düzenlenmemesi Gerekenler
- `.git/`, `build/`, `dist/` (otomatik derleme/paketleme çıktıları).
- `sdk-input/src/trainer_update.rc.in` çıktıları ve `build/*/_deps/minhook-*` bağımlılıkları.
- Oyun kurulum dizini (`C:\Grand Theft Auto VI\game\Larp\mods`) yalnızca derlenmiş `.dll`/`.exe` kopyalamak içindir; kaynak kod buraya yazılmaz.

*Son güncelleme: 2026-12-07*

---

## 3. Sohbette Alınan Kararlar ve Proje Kuralları

### 3.1 Kesinleşmiş Kararlar
- **Para Birimleri Ayrımı (`2026-12-07`):**
  - **Nakit (`cash`):** `0x96F2DE61` (`local_cash_rva = 0x00B7C9E0`).
  - **Banka (`bank`):** `0x545AA73A` (yedek `0x3CC9BCDC`, `local_bank_rva = 0x00B7C910`). Oyuncunun harcanabilir banka/hesap bakiyesi budur.
  - **Ev İçi Depo / Stash (`stash`):** `0xA1768710` (`local_stash_rva = 0x00B7C990`). Menüde **Bankaya para ekle** satırının altında **Depoya para ekle** (`action.stash`) olarak ayrı sunulur.
- **Cüzdan (`cash`) ve Ev İçi Depo (`stash`) 20.000 Üst Sınırı (`2026-12-07`):**
  - Hem `Cüzdana para ekle` (`cash`) hem `Depoya para ekle` (`stash`) en fazla `20.000` bakiyeye çıkabilir; menüdeki seçilebilir miktar kalan boşluğa (`20.000 - mevcut bakiye`) göre dinamik olarak daraltılır ve `wallet.cpp` içindeki `max_wallet_cash = 20000LL` sınırı bellek yazımını da korur. **Banka (`bank`)** bu sınıra tabi değildir.
- **Menü Davranış Varsayılanları (`2026-12-07`):**
  - `Dışarı tıklayınca kapat` (`close_on_outside`) varsayılan **Açık**.
  - `Sol alt bilgi yazısı` (`version_display`) varsayılan **Sadece açılışta** (açılışta `F5 Mod menüsü | Kurulu v...` gösterilir, oyundan `weapon_count() > 0` gelince tamamı gizlenir; ayrıca `Sürümü açılışta gizle`, `Her zaman` ve `Kapalı` seçenekleri bulunur).
- **CMake Üreteci (`2026-12-07`):** Bu makinede Visual Studio 2026 kurulu olduğu için `scripts/build.ps1` çağrısında `-Generator "Visual Studio 18 2026"` kullanılmalıdır (varsayılan `"Visual Studio 17 2022"` değildir).

### 3.2 Reddedilen veya Yapılmaması Gereken Şeyler
- **İzinsiz `git push` YASAK:** Kullanıcı açıkça söylemeden uzak repoya `git push` yapılmayacak; yalnızca yerel `git commit` atılabilir.
- **Oyun Çalışırken Zorla Dosya Ezme:** Oyun açıkken `C:\Grand Theft Auto VI\game\Larp\mods` altındaki DLL'ler kilitli olabilir; kilitliyse kullanıcıya bildirilmeli, oyun kapatıldıktan sonra kopyalanmalıdır.
- **Banka ve Stash'i Karıştırma:** Önceden `api_add_bank` yanlışlıkla `0xA1768710` (stash) hash'ini kullanıyordu ve gerçek banka (`local_bank_rva`) değişmiyordu. Bu iki hedef ayrı tutulmalıdır.

### 3.3 Kod Yazım Kuralları
- `sdk-input/src/game/*.cpp` içindeki tüm oyun fonksiyon çağrıları `__try / __except` (`guarded_*`) içinde yapılmalıdır; `__try` kullanan fonksiyonlarda C++ nesnesi bulundurulmamalıdır.
- `cheat-source/src/mod.cpp` içine yeni bir Türkçe metin veya menü satırı eklendiğinde `sdk-input/src/trainer_english.inc` dosyasına karşılık gelen İngilizce çevirisi eklenmelidir.
- Yeni bir aksiyon eklendiğinde `home_binding_ids[]` ve ilgili `menu_test` beklentileri uyumlu tutulmalıdır.

### 3.4 Sürümleme ve Paketleme Kuralları
- Sürüm `VERSION.txt` üzerinden takip edilir (şu an `0.15.0`).
- `scripts/next-version.py` `patch >= 9` olduğunda bir sonraki sürümü `minor + 1, 0` olarak üretir (`0.14.9` → `0.15.0`).
- `.github/workflows/release.yml` normal `push`/`pull_request` üzerinde yalnızca derleme + test (`build` işi) çalıştırır; release yalnızca `workflow_dispatch` ile tetiklenir ve özel `-source.zip` üretmez (yalnızca `-win-x64.zip`, `manifest.json`, `manifest.sig`).

### 3.5 Kullanıcı Tercihleri ve İletişim Kuralları
- **Dil:** Kullanıcı ile iletişim Türkçe, kısa ve net; kod ve commit mesajları İngilizce, yapay zeka klişelerinden arındırılmış düz teknik dilde olmalıdır.
- **Onay:** Uzak repoya push veya büyük mimari kararlar öncesi kullanıcı onayı alınır.

*Son güncelleme: 2026-12-07*

---

## 4. Bugüne Kadar Yapılan İşler (Changelog)

- **`2026-12-07` — Banka para birimi düzeltmesi ve Ev İçi Depo (`stash`) seçeneği (commit `86bcd7d`)**
  - **Ne yapıldı:** `api_add_bank` fonksiyonu `0x545AA73A` (yedek `0x3CC9BCDC`) gerçek banka para birimi hash'ine yönlendirildi. Ev içi depo (`0xA1768710`) için `add_stash` API'si ve menüde **Bankaya para ekle** altına **Depoya para ekle** (`action.stash`) seçeneği ile İngilizce çevirileri eklendi.
  - **Etkilenen dosyalar:** `sdk-input/include/victory_mod_sdk.h`, `sdk-input/src/game/game.h`, `sdk-input/src/game/core.cpp`, `sdk-input/src/game/wallet.cpp`, `cheat-source/src/mod.cpp`, `sdk-input/src/trainer_english.inc`.
  - **Motivasyon:** Önceki sürümde (`2ecd42c`) banka ekleme seçeneği yanlışlıkla `0xA1768710` (stash) üzerine yazıyordu; oyuncunun gerçek banka bakiyesi değişmiyordu ve kullanıcı ev içi deponun da ayrı olarak düzenlenebilmesini istedi.
- **`2026-12-07` — Ev içi depo sınırı araştırması**
  - **Ne yapıldı:** `game_scarlett_master.exe` üzerinde `0xA1768710` referansları (`0x00B7C990` ve `0x02ECAEAA`) incelendi. Native executable'da `stash` için sabit bir üst limit kontrolü olmadığı (`int64` bakiye), mevcut sınırın trainer tarafındaki `max_cash = 2000000000LL` (`wallet.cpp`) ve menü seçimi `money_amount_max = 1000000000` (`mod.cpp`) olduğu doğrulandı.
- **`2026-12-07` — Sürüm artışı ve release sadeleştirmesi (commit `5dc18fc`, `f933a12`)**
  - **Ne yapıldı:** `scripts/next-version.py` `patch >= 9` durumunda `minor + 1, 0` (`0.14.9` → `0.15.0`) üretecek şekilde güncellendi. `.github/workflows/release.yml` içinden özel `-source.zip` üretimi ve release'e eklenmesi kaldırıldı.
  - **Etkilenen dosyalar:** `scripts/next-version.py`, `.github/workflows/release.yml`.
- **`2026-12-07` — Dışarı tıklayınca kapatma ve sol alt bilgi çubuğu modları (commit `be3d4c8` ve sonrası)**
  - **Ne yapıldı:** Panel sınırları (`panel_bounds`) dışına tıklandığında menüyü kapatan `Dışarı tıklayınca kapat` ayarı (varsayılan Açık) ve `game::api()->weapon_count() > 0` durumuna bağlı `Sol alt bilgi yazısı` (`Sadece açılışta` / `Sürümü açılışta gizle` / `Her zaman` / `Kapalı`, varsayılan `Sadece açılışta`) eklendi; artık `Mod menüsü` ve `Kurulu v...` yazılarının ikisi birden yönetiliyor.
  - **Etkilenen dosyalar:** `sdk-input/src/menu_preferences.h`, `sdk-input/src/host.h`, `sdk-input/src/host.cpp`, `sdk-input/src/menu.cpp`, `sdk-input/src/trainer_english.inc`, `vitals-check/panel_test.cpp`.
- **`2026-12-07` — Cüzdan ve depo için 20.000 dinamik sınır (commit `f5e71eb`)**
  - **Ne yapıldı:** `cash` ve `stash` için `20.000` tavanı ve kalan boşluğa (`20.000 - bakiye`) göre uyumlu miktar seçimi eklendi; `wallet.cpp` içindeki `add_currency_balance` da `20.000` tavanını uygular.
  - **Etkilenen dosyalar:** `cheat-source/src/mod.cpp`, `sdk-input/src/game/wallet.cpp`.
- **Önceki Önemli Adımlar (Özet):**
  - `cd8cac7`: `v0.15.0` release yayınlandı (banka/depo ayrımı ve `-source.zip` kaldırma dahil; `be3d4c8` ve `f5e71eb` ise `v0.15.0` sonrasında `main`'e eklendi).
  - `ad5bc13`: Fare bağlamaları, pencere saydamlığı, koşu hızı, eşya listesi ve güncelleyici düzeltmeleri.

*Son güncelleme: 2026-12-07*

---

## 5. Son Bilinen Durum (Current State Snapshot)

- **Proje Aşaması:** Aktif geliştirme / Beta (`VERSION.txt`: `0.15.0`; `be3d4c8` ve `f5e71eb` `v0.15.0` sonrası `main`'de bekliyor, bir sonraki release `v0.15.1`).
- **Git Durumu:**
  - **Aktif Branch:** `main`
  - **Son Bilinen Commit:** `f5e71eb` — `Cap cash and stash additions at 20000 with remaining balance limit`
  - **Bekleyen Değişiklik:** Temiz (`origin/main` ile senkronize).
- **Son Başarılı Build ve Test Durumu (`2026-12-07`):**
  - `scripts/build.ps1 -Generator "Visual Studio 18 2026"` çıkış kodu `0` ile tamamlandı.
  - `panel_test.exe`, `menu_test.exe`, `extras_test.exe`, `vehicle_target_test.exe` testlerinin tamamı geçti (`60` aksiyon kısayolu, `543` aksiyon/durum kontrolü, `456` panel seçimi).
- **Son Deploy Bilgisi (`2026-12-07`):**
  - `gta6-mod-sdk.dll`, `menu_focus.exe`, `GTA6ViceTrainer.dll` ve `PlayerVitals.dll` dosyaları `C:\Grand Theft Auto VI\game\Larp\mods` klasörüne kopyalandı ve SHA-256 doğrulamaları eşleşti.
- **Çalışma Durumu Özeti:**
  - Derleme ve çevrimdışı testler: Çalışıyor.
  - Dışarı tıklayınca kapatma ve açılışta sürüm gizleme (`be3d4c8`): Derlendi, birim testleri geçti, oyuna kopyalandı.
  - `20.000` cüzdan/depo sınırı (`f5e71eb`) ve banka (`0x545AA73A` / `0x3CC9BCDC`): Derlendi, oyuna kopyalandı; **oyun içinde canlı test bekleniyor**.

*Son güncelleme: 2026-12-07*

---

## 6. Devam Eden veya Yarım Kalan İşler

| Durum | Açıklama | Bloke Eden / Not | Son Tarih | Karmaşıklık |
|---|---|---|---|---|
| Beklemede | `be3d4c8` ve `f5e71eb` (dışarı tıklama, açılışta sürüm gizleme, `20.000` cüzdan/depo sınırı, banka `0x545AA73A`) oyun içi canlı testi | Kullanıcının oyunu açıp denemesi bekleniyor | 2026-12-07 | Düşük |
| Beklemede | `v0.15.1` release'inin tetiklenmesi (`be3d4c8` + `f5e71eb` dağıtımı için) | Kullanıcı istediğinde `workflow_dispatch` ile yayınlanacak | 2026-12-07 | Düşük |

- **Sıradaki İlk Somut Adım (Next Action Item):**
  Kullanıcıdan oyun içi test geri bildirimini al: (1) dışarı tıklayınca menünün kapanıp kapanmadığını, (2) silahlar yüklendikten sonra sol alttaki `Kurulu v...` yazısının silindiğini, (3) cüzdan ve depoda `20.000` sınırının kalan tutara göre uyumlu çalıştığını doğrula. Sorun yoksa kullanıcı istediğinde `v0.15.1` release akışını tetikle.
- **Kabul Kriteri (Definition of Done):**
  Oyun içinde hem **Bankaya para ekle** hem **Depoya para ekle** bakiyelerinin doğru hedefe yazıldığı, HUD/oyun içinde geçerli kaldığı ve `gta6-mod-sdk.log` içinde hata/uyarı üretmediği doğrulanmış olmalıdır.

*Son güncelleme: 2026-12-07*

---

## 7. Bilinen Hatalar, Riskler ve Tuzaklar

### 7.1 Bilinen Hatalar ve Dikkat Noktaları
- **Banka vs. Stash Karışıklığı Riski:** Oyunun HUD fonksiyonu `wallet_hud_update_rva` (`0x00B7CA60`) `stash` parametresini de alır; ancak oyuncunun harcanabilir banka bakiyesi `local_bank_rva` (`0x00B7C910`, `0x545AA73A` / `0x3CC9BCDC`) üzerinden okunur.
- **Banka Oyun İçi Limiti:** Kullanıcı önceki testlerde oyun içinde bankada ~15K civarı bir oyun/senaryo sınırıyla karşılaştığını bildirmiştir (ör. toplam harcanabilir nakit+banka 15.913 iken artmaması gibi). `add_currency_balance` doğrudan envanter item miktarını değiştirir, ancak oyun kendi senaryo/script katmanında bir kısıtlama uyguluyorsa `gta6-mod-sdk.log` içindeki `title bank=...` değerinden kontrol edilmelidir.

### 7.2 Riskler
- `game_scarlett_master.exe` güncellenirse `sdk-input/src/game/*.cpp` içindeki RVA imzaları (`signatures`) eşleşmeyebilir ve özellik otomatik olarak kilitlenir (`wallet locked` vb.).

### 7.3 Önceki Sohbetlerde Karşılaşılan Zorluklar
- **CMake Generator Uyuşmazlığı:** `scripts/build.ps1` varsayılan olarak `"Visual Studio 17 2022"` kullanır; bu sistemde VS 2026 kurulu olduğu için `-Generator "Visual Studio 18 2026"` verilmezse CMake yapılandırması başarısız olur.
- **İki Farklı Çalışma Klasörü:** Masaüstündeki `C:\Users\Efe umut\Desktop\GTA VI Mod Yedekleri` klasörü çalışma alanı olarak açık olabilir; ancak asıl Git reposu `C:\Users\Efe umut\Documents\GitHub\gta6-vice-trainer` dizinindedir. Tüm düzenlemeler ve git işlemleri GitHub reposunda yapılmalıdır.

*Son güncelleme: 2026-12-07*

---

## 8. Test ve Doğrulama Komutları

### Windows PowerShell — Derleme ve Tüm Testler

```powershell
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $cmake = 'C:\Program Files\Microsoft Visual Studio\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
}
& "C:\Users\Efe umut\Documents\GitHub\gta6-vice-trainer\scripts\build.ps1" -CMake $cmake -Generator "Visual Studio 18 2026"
```

- **Beklenen Başarılı Çıktı:** Komut `0` çıkış koduyla bitmeli ve sonunda şu satırlar görünmelidir:
  - `Tabs, arrows, row actions, wheel, close, drag and reopen passed`
  - `Language, shortcut capture, duplicate prevention, remapping and persistence passed`
  - `Update notices and installed version transition passed`
  - `456 panel selections and six full-length selected values passed`
  - `543 action and state checks passed`
  - `Vehicle target checks passed`
  - `Menu tests passed (60 action shortcut IDs and six categories)`

### Windows PowerShell — Mod Dosyalarını Oyuna Kopyalama (LARP)

```powershell
$repo = "C:\Users\Efe umut\Documents\GitHub\gta6-vice-trainer\build"
$dest = "C:\Grand Theft Auto VI\game\Larp\mods"
Copy-Item "$repo\sdk-input\Release\gta6-mod-sdk.dll" "$dest\gta6-mod-sdk.dll" -Force
Copy-Item "$repo\sdk-input\Release\menu_focus.exe" "$dest\menu_focus.exe" -Force
Copy-Item "$repo\cheat-source\Release\GTA6ViceTrainer.dll" "$dest\GTA6ViceTrainer.dll" -Force
Copy-Item "$repo\vice-reference\Release\PlayerVitals.dll" "$dest\PlayerVitals.dll" -Force
```

*Son güncelleme: 2026-12-07*

---

## 9. Release / Paketleme Checklist'i

1. `VERSION.txt` ve `RELEASE-NOTES.txt` dosyalarının güncel olduğundan emin ol.
2. `scripts/build.ps1` ile tüm Release hedeflerinin derlendiğini ve 4 testin tamamının geçtiğini doğrula.
3. `scripts/package.py` ile dağıtım paketini üret ve gerekirse `scripts/sign.ps1` / `scripts/verify-release.ps1` ile imzayı doğrula.
4. `build/`, `.git/`, yerel loglar ve özel imzalama anahtarlarının pakete girmediğini kontrol et.
5. Kullanıcı onayı olmadan `git push` veya GitHub Release yayınlama yapma.

*Son güncelleme: 2026-12-07*

---

## 10. Ortam Değişkenleri ve Gizli Bilgiler Rehberi

Bu projede `.env` dosyası veya çalışma zamanı API anahtarı bulunmamaktadır. Release imzalama için yerel kod imzalama sertifikası ve `scripts/ReleasePublicKey.xml` (açık anahtar) kullanılır; gizli anahtarlar veya parolalar repoya veya bu dosyaya kesinlikle yazılmaz.

*Son güncelleme: 2026-12-07*

---

## 11. Mimari Notlar ve Tasarım Kararları (ADR)

- **ADR-001 (`2026-12-07`) — Kabul Edildi — Banka ve Ev İçi Depo Para Birimlerinin Ayrılması:**
  - **Bağlam:** Önceki uygulamada `api_add_bank`, `0xA1768710` (ev içi depo / stash) hash'ini hedeflediği için oyuncunun gerçek banka bakiyesini (`0x545AA73A` / `0x3CC9BCDC`) etkilemiyordu.
  - **Karar:** `api_add_bank` gerçek banka hash'lerine (`0x545AA73A`, yedek `0x3CC9BCDC`) çekildi; `0xA1768710` için `api_add_stash` ve menüde ayrı `Depoya para ekle` satırı eklendi.
  - **Sonuç:** `victory_game_api` struct'ının sonuna `add_stash` eklendi; mevcut API uyumluluğu korundu ve her iki bakiye bağımsız yönetilebilir hale geldi.

*Son güncelleme: 2026-12-07*

---

## 12. Bağımlılık Haritası ve Entegrasyon Notları

- `cheat-source` (`GTA6ViceTrainer.dll`) -> `sdk-input/include/victory_mod_sdk.h` arayüzünü kullanır.
- `sdk-input` (`gta6-mod-sdk.dll`) -> `MinHook` (CMake FetchContent ile `build/sdk-input/_deps/minhook-src`) ve `game_scarlett_master.exe` RVA imzalarıyla etkileşir.
- `vice-reference` (`PlayerVitals.dll`) -> `MinHook` kullanarak oyun script fonksiyonlarını çağırır.
- `vitals-check` -> `cheat-source` ve `sdk-input` başlık/kaynaklarını doğrudan derleyip çevrimdışı test eder.

*Son güncelleme: 2026-12-07*

---

## 13. Kullanıcı Profili ve İletişim Bağlamı

- **Dil ve Üslup:** Türkçe iletişim, kısa, doğrudan ve teknik doğrulamaya dayalı yanıtlar.
- **Çalışma Tarzı:** Kullanıcı önce analiz/doğrulama, ardından onaylı değişiklik ister; yerelde commit atılmasına izin verir ancak **kendisi açıkça söylemeden `git push` yapılmasını istemez**.
- **Ortam:** Windows 11, PowerShell (`pwsh`), Visual Studio 2026 (`Visual Studio 18 2026`), oyun kurulumu `C:\Grand Theft Auto VI\game\Larp\mods`, Git reposu `C:\Users\Efe umut\Documents\GitHub\gta6-vice-trainer`.

*Son güncelleme: 2026-12-07*

---

## 14. Yeni Asistan İçin Başlangıç Talimatı

> "Bu proje, önceki bir AI oturumunun devamıdır. Lütfen önce kök dizindeki `AI_HANDOFF.md` dosyasını oku, özellikle Bölüm 5 ve Bölüm 6'daki 'Sıradaki İlk Somut Adım'ı incele. Hazır olduğunda nereden devam edeceğimizi teyit ederek işe başla."

*Son güncelleme: 2026-12-07*
