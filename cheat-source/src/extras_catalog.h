#pragma once
#include <cstddef>
namespace extras {
// Parked vehicle selection checks live slots and round-trips entity references.
inline constexpr bool vehicle_access_enabled = true;
enum Page { Home, Movement, Vehicle, Player, World, Settings, PageCount };
inline constexpr int partial_vitals = -17;
inline constexpr int queue_full = -18, duplicate_request = -19, jump_speed_limit = -20;
inline constexpr int tagged_results = 5, submit_action = 6, toggle_at_execution = 15;
enum Id { Jump, Run, Launch, Step, Partner, Bring, Repair, Wash, Tyres, Flip, Boost, Stop, CarJump, Doors, Engine, Headlights, AutoRepair, Nearest, Kit, Stars, AllVitals, Clock, ShiftClock, FreezeClock, Slow, Weather, Gravity, Traffic, Peds, Scatter, Radio, Camera, Effects, RemoveTracker, DisableAlarm, Refuel, Nitro, ExplosiveAmmo, OneShotKill, Noclip, SelectVehicleTarget, ClearVehicleTarget, Count };
struct Feature { Page page; const char* label; const char* description; const char* choices[13]; int count; bool toggle; };
inline constexpr Feature features[] = {
    {Movement, "Süper zıplama", "Yaya durumdayken her zıplamaya bir kez güç katar.", {"Kapalı", "Açık"}, 2, true},
    {Movement, "Hızlı koşu", "Koşma hızını ayarlar.", {"Normal", "1.5x", "2x", "3x"}, 4, false},
    {Movement, "Yukarı ışınlan", "Yaya durumdayken seni 25 metre yukarı taşır.", {}, 0, false},
    {Movement, "İleriye git", "Baktığın yönde 5 metre ilerletir.", {}, 0, false},
    {Movement, "Diğer karaktere git", "Ulaşılabiliyorsa diğer ana karakterin yanına gider.", {}, 0, false},
    {Movement, "Diğer karakteri getir", "Diğer ana karakteri yanına getirir.", {}, 0, false},
    {Vehicle, "Aracı onar", "Bindiğin aracın hasarını onarır.", {}, 0, false},
    {Vehicle, "Aracı yıka", "Aracın gövdesindeki kiri temizler.", {}, 0, false},
    {Vehicle, "Lastikleri onar", "Hasarlı lastikleri onarır.", {}, 0, false},
    {Vehicle, "Aracı düzelt", "Devrilen aracı yönünü koruyarak tekerlerinin üstüne getirir.", {}, 0, false},
    {Vehicle, "Aracı hızlandır", "Aracın ileri hızını saniyede 15 metre artırır.", {}, 0, false},
    {Vehicle, "Aracı durdur", "Aracın hızını sıfırlar.", {}, 0, false},
    {Vehicle, "Aracı zıplat", "Aracı yukarı doğru iter.", {}, 0, false},
    {Vehicle, "Araç kapıları", vehicle_access_enabled ? "Kapıları kontrol eder. Yaya durumdayken Kilidi aç, yakındaki aracı seçer." : "Bindiğin aracın kapılarını kontrol eder.", {"Aç", "Kapat", "Kilitle", "Kilidi aç"}, 4, false},
    {Vehicle, "Araç motoru", "Motoru çalıştırır veya durdurur.", {"Çalıştır", "Durdur"}, 2, false},
    {Vehicle, "Farlar", "Farları açar, kapatır veya normal ayara döndürür.", {"Normal", "Aç", "Kapat"}, 3, false},
    {Vehicle, "Otomatik onarım", "Hedef aracı veya bindiğin aracı düzenli aralıklarla onarır.", {"Kapalı", "Açık"}, 2, true},
    {Vehicle, "Yakındaki araca bin", vehicle_access_enabled ? "Seçili veya yakındaki uygun aracın kilidini açıp sürücü koltuğuna bindirir." : "Oyun 50 metre içinde uygun araç bulursa bindirir.", {}, 0, false},
    {Player, "Silah seti ver", "Hikâye modundaki dört silah setinden birini verir.", {"Temel", "Silahşor", "Ağır silahlar", "Gizlilik"}, 4, false},
    {Player, "Aranma seviyesini ayarla", "Kovalamacayı bitirip seçtiğin yıldız sayısını uygular.", {"0", "1", "2", "3", "4", "5"}, 6, false},
    {Player, "Tüm karakter değerlerini doldur", "Altı karakter değerinden üst sınırı bilinenleri doldurur.", {}, 0, false},
    {World, "Günün vakti", "Oyun saatini seçtiğin vakte getirir.", {"Şafak", "Öğle", "Gün batımı", "Gece yarısı"}, 4, false},
    {World, "Saati ileri veya geri al", "Oyun saatini bir saat ileri veya geri alır.", {"+1 saat", "-1 saat"}, 2, false},
    {World, "Saati dondur", "Oyun saatini durdurur veya yeniden başlatır.", {"Kapalı", "Açık"}, 2, true},
    {World, "Oyun hızı", "Oyunun akış hızını ayarlar.", {"Normal", "75%", "50%", "25%"}, 4, false},
    {World, "Hava durumu", "Hava türünü seç. Normal ile denetimi oyuna bırak.", {"Normal", "Güneşli", "Açık", "Yüksek basınç", "Değişken", "Sisli", "Yoğun sis", "Sağanak", "Gök gürültülü", "Şimşekli", "Tropik fırtına", "Kasırga"}, 12, false},
    {World, "Yer çekimi", "Dünyadaki yer çekimini ayarlar.", {"Normal", "Düşük", "Çok düşük", "Yok"}, 4, false},
    {World, "Trafik yoğunluğu", "Trafikteki araç yoğunluğunu ayarlar.", {"Normal", "Yok", "25%", "50%", "150%", "200%"}, 6, false},
    {World, "Yaya yoğunluğu", "Çevredeki yaya yoğunluğunu ayarlar.", {"Normal", "Yok", "25%", "50%", "150%", "200%"}, 6, false},
    {World, "Yayaları kaçır", "Çevredeki yayaların kaçmasını sağlar.", {"Kapalı", "Açık"}, 2, true},
    {World, "Sonraki radyo parçası", "Radyoda sonraki parçaya geçer.", {}, 0, false},
    {World, "Kamera sarsıntısını durdur", "Oyun kamerasındaki mevcut sarsıntıyı keser.", {}, 0, false},
    {World, "Görüntü filtresini temizle", "Etkin renk ve ışık filtresini kaldırır.", {}, 0, false},
    {Vehicle, "Takip cihazını kaldır", "Hedefteki veya bindiğin araçtaki doğrulanmış takip cihazını çıkarır.", {}, 0, false},
    {Vehicle, "Alarmı kapat", "Hedefteki veya bindiğin araçtaki etkin alarmı kapatır.", {}, 0, false},
    {Vehicle, "Yakıtı doldur", "Bindiğin veya seçtiğin aracın yakıtını doldurur.", {}, 0, false},
    {Vehicle, "Sınırsız nitro", "Araca nitro takar ve sürerken dolu tutar.", {"Kapalı", "Açık"}, 2, true},
    {Home, "Patlayıcı mermiler", "Nişan alınan hedefe veya vurulan noktaya ateş edildiğinde patlama oluşturur.", {"Kapalı", "Açık"}, 2, true},
    {Home, "Tek atışta öldürme", "Nişan alınan karakterleri tek atışta öldürür.", {"Kapalı", "Açık"}, 2, true},
    {Player, "No clip", "Çarpışmayı kapatır ve WASD, Boşluk, Ctrl ve Shift ile serbestçe uçmanı sağlar.", {"Kapalı", "Açık"}, 2, true},
    {Vehicle, "Baktığım aracı seç", "Kameranın ortasında ilk görülen aracı seçer.", {}, 0, false},
    {Vehicle, "Araç hedefini bırak", "Araç işlemlerini normal araç seçimine döndürür.", {}, 0, false},
};
static_assert(sizeof(features)/sizeof(features[0]) == Count);
}

