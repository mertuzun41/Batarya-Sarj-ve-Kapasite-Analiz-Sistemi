[Türkçe](README.md) | **English**

# Battery Charging and Capacity Analysis System

A single-board test device I am developing to charge 1S–4S Li-ion and LiPo battery packs, measure their capacity through controlled discharge, and monitor test data wirelessly.

**Status:** The schematic, four-layer PCB, and manufacturing files are complete. The board has not been assembled yet. The firmware and web interface have only been tested in simulation; there are no measurements from real hardware.

The project is the subject of my 2026 TÜBİTAK 2209-A application on a wirelessly monitored, buck-boost-based battery charging and capacity test system.

![3D render of the battery test board](gorseller/kart_3d.png)

*3D render: produced in Blender from the KiCad design, not a photo of an assembled board. Some components are shown with similar 3D models.*

## Key Specifications

| Item | Details |
|---|---|
| Supported batteries | 1S–4S Li-ion / LiPo packs with a BMS |
| Charging stage | BQ25798 buck-boost charger IC, I²C control |
| Control and communication | ESP32-S3-WROOM-1 N16R8, Wi-Fi |
| Capacity measurement | PWM-controlled discharge, 0.1 Ω shunt resistor, external resistive load |
| Temperature measurement | External 10 kΩ NTC |
| PCB | 4 layers, 89.3 × 76.3 mm, 106 components, 94 nets |
| Design tool | KiCad 10 |

## System Architecture

![Block diagram of the battery charging and capacity analysis system](gorseller/blok_diyagrami_en.png)

- **Input:** The board can be powered from two separate inputs. Each has a fuse and a back-to-back MOSFET pair; the BQ25798 selects the appropriate input.
- **Charging:** The buck-boost topology can charge the pack whether the input voltage is below or above the battery voltage.
- **Discharging:** The battery is discharged into an external resistive load through a PWM-driven MOSFET. The mAh and Wh values are calculated by accumulating current and power over time.
- **Monitoring:** The ESP32-S3 creates its own Wi-Fi network and serves the web interface without an internet connection.

## Connections

| Connector | Function |
|---|---|
| J1, J2 | Power inputs |
| J3 | Battery pack |
| J4 | External 10 kΩ NTC |
| J5 | USB-C: programming and communication |
| J6 | UART debugging |
| J7 | 12 V fan |
| J8 | External discharge load |

| Signal | ESP32-S3 GPIO |
|---|---:|
| I²C SCL / SDA | 8 / 9 |
| BQ25798 INT / STAT | 10 / 11 |
| Charge enable (CHG_EN) | 12 |
| Discharge PWM | 4 |
| Fan | 5 |
| Discharge current (ADC) | 1 |

## Hardware Design

| Charging stage (3D render) | USB-C and ESP32-S3 (3D render) |
|---|---|
| ![Close-up 3D render of the BQ25798 charging stage](gorseller/kart_3d_sarj_kati.jpg) | ![Close-up 3D render of the USB-C connector and ESP32-S3 module](gorseller/kart_3d_usb_esp32.jpg) |

![Schematic of the BQ25798 charging stage](gorseller/sematik_sarj_kati.png)

All sheets: [schematic PDF](donanim/Batarya_Test_Cihazi_RevC_Sematik.pdf)

| Check (KiCad 10.0.4) | Result |
|---|---|
| ERC | 0 errors, 4 warnings |
| DRC | 0 errors, 0 unconnected items |

The DRC reports text size and silkscreen warnings. The schematic parity check also gives warnings because the references of 10 components were replaced on the board with functional names such as IN1, PACK, and USB-C.

## Firmware and Web Interface

![Simulation view of the web interface](gorseller/web_arayuzu_benzetim.png)

*This view comes from the simulation; the values are not real measurements.*

- Test programs made up of charge, rest, and discharge steps
- Live voltage, current, power, temperature, mAh, and Wh monitoring
- Log comparison and CSV export
- Stop conditions for an open NTC, temperature, voltage, input loss, and communication faults

To try the interface, download [arayuz/index.html](arayuz/index.html) and open it in a browser; the simulation runs when no board is connected. Build, upload, and first power-up steps are on the [firmware page](yazilim/README.md), and the protocol between the board and the interface is described in [PROTOKOL.md](arayuz/PROTOKOL.md). The interface and these two documents are in Turkish.

## Verification Targets

These are design targets, not measured results:

- Voltage measurement error of at most 2% and current measurement error of at most 5%
- Deviation of at most 5% in capacity and energy calculations
- Delivery of at least 99% of records to the interface during a 60-minute test

## Known Limitations

- The board has no cell balancing or electronic reverse-polarity protection. Only packs with a BMS and a polarized connector should be used.
- The cell count is not detected automatically; the user selects it.
- The 3.3 V supply is marginal at low input voltage. Startup from USB alone or from a depleted 1S pack must be verified on the board.
- The 12 V fan output is supplied by a linear regulator, so 12 V is not available with 1S and 2S packs and is not guaranteed with 3S packs or 4S packs at low voltage.
- The capacity calculation covers only the load branch current and excludes the board's own consumption.

**Safety:** Lithium batteries can catch fire if charged incorrectly. The design has not been verified on real hardware, so these files should not be treated as a production-ready product.

## My Contribution

I designed the schematic and the four-layer PCB in KiCad, completed the design rule checks, and prepared the Gerber files and bill of materials. My next steps are board assembly, staged first power-up, and measurement verification.

## Repository Contents

| Folder | Contents |
|---|---|
| [donanim](donanim) | KiCad project and schematic PDF |
| [uretim](uretim) | Gerber and drill files, bill of materials |
| [yazilim](yazilim) | ESP32-S3 firmware (PlatformIO) and computer-based tests |
| [arayuz](arayuz) | Web interface and protocol document |

**Academic advisor:** Assoc. Prof. Dr. Mehmet Dal, Kocaeli University

[Mert Uzun - Project Portfolio](https://github.com/mertuzun41/Projeler/blob/main/README.en.md) | [LinkedIn](https://www.linkedin.com/in/mertuzun41/)
