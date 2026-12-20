
## 📌 Pinout & Skema Koneksi

### 1. Modul Audio I2S
| Nama Pin Modul | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| **BCLK** (Bit Clock) | `GPIO 26` | Clock sinyal data audio digital |
| **LRCK / WS** (Word Select) | `GPIO 25` | Left / Right Channel Clock |
| **DOUT / SD** (Data Out) | `GPIO 22` | Data Audio Digital Out |

---

### 2. Modul MicroSD Card (HSPI)
| Nama Pin SD Card | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| **SD_CS / DAT3** | `GPIO 15` | SPI Chip Select |
| **SD_MOSI / DI** | `GPIO 13` | SPI Data Input |
| **SD_MISO / D0** | `GPIO 12` | SPI Data Output |
| **SD_SCK / SCLK** | `GPIO 14` | SPI Clock |

---

### 3. Modul Display ST7789


| Nama Display | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| **TFT_MOSI** | `GPIO 23` | SPI Data Output |
| **TFT_SCLK** | `GPIO 18` | SPI Clock |
| **TFT_DC** | `GPIO 2` | Data Control |
| **TFT_RST** | `GPIO 4` | Reset Pin |
| **TFT_BL** | `GPIO 27` | Backlight Pin |W

---

### 4. Tombol Navigasi (Push Buttons)
*(Semua tombol dikonfigurasi menggunakan internal `INPUT_PULLUP`. Hubungkan salah satu kaki tombol ke Pin ESP32 dan kaki lainnya ke **GND**).*

| Nama Tombol | Pin ESP32 | Fungsi Ringkas |
| :--- | :--- | :--- |
| **BTN_UP** | `GPIO 32` |
| **BTN_DOWN** | `GPIO 21` |
| **BTN_RIGHT** | `GPIO 5` | 
| **BTN_LEFT** | `GPIO 33` | 
| **BTN_CENTER**| `GPIO 0` |

---

### 4. Baterai & Control Backlight
| Fungsi | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| **PIN_BATTERY** | `GPIO 35` | Pembacaan Analog ADC Baterai (R1 = 10kΩ, R2 = 10kΩ) |
| **TFT_BL** | *(Pin BL Display)* | Kontrol Backlight Display (HIGH = Nyala, LOW = Mati) |

---

### 5. Turn Off (Deep Sleep)
- Menu: `Settings → Turn Off` → konfirmasi `Turn Off` (fokus awal di `Cancel`).
- Saat mati, audio/BT dihentikan, PWM backlight dilepas lalu **TFT_BL (GPIO27) dipaksa LOW dan di-hold** oleh RTC GPIO agar layar tetap mati selama deep sleep. Saat bangun, hold dilepas dan PWM dipasang kembali.
- Bangun perangkat dengan menekan tombol **LEFT (GPIO33)**. Karena GPIO33 memakai `INPUT_PULLUP` aktif-LOW, `esp_sleep_enable_ext0_wakeup(GPIO33, 0)` dipakai dan pull-up RTC tetap diaktifkan.
- Tekan-tombol saat bangun otomatis diabaikan (`input_init(wokeByLeft)`) sehingga tidak memicu aksi `back` setelah reboot.

> Catatan build: dukungan deep sleep menambah kode IRAM. `IRAM_ATTR` pada `CeltDecoder::celt_inner_prod_c` di `ESP32-audioI2S-master/src/opus_decoder/celt.cpp` dilepas agar `iram0_0_seg` tidak overflow. Fungsi tersebut hanya dipanggil dari task decoder (bukan ISR), jadi aman dijalankan dari flash.
