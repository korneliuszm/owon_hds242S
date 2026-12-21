# FreeHDS dla Owon HDS242S

[English README](README.md)

Alternatywny firmware o otwartym kodzie dla ręcznego oscyloskopu, multimetru i generatora **Owon HDS242S** (płytka V12:
GD32F303VGT6, 1 MB flasha, firmware fabryczny V11/V12, FPGA Anlogic EG4X20).

To **fork projektu [jlpoltrack/FreeHDS](https://github.com/jlpoltrack/FreeHDS)** (GPL-3.0), zmieniony tak, żeby pasował
do HDS242S. FreeHDS z kolei wzoruje interfejs i polecenia SCPI na [OpenOSC](https://github.com/bve/OpenOSC), bez kopiowania
jego kodu. Pochodzenie kodu i licencje: [NOTICE.md](NOTICE.md).

> [!WARNING]
> **Projekt jest w trakcie rozwoju, a firmware został sprawdzony na jednym egzemplarzu HDS242S.** Jeśli potrzebujesz
> sprawdzonego działania, zostań przy firmware fabrycznym.
>
> **Instalujesz go na własną odpowiedzialność. Autorzy nie odpowiadają za uszkodzone urządzenia.**

> [!IMPORTANT]
> **Powrót do firmware fabrycznego wymaga Twojej własnej kopii zapasowej.** Owon nie publikuje pliku firmware dla tego
> modelu, więc jedyną drogą powrotu jest pełna kopia flasha, którą zrobisz przez SWD przed pierwszą instalacją.
> Potrzebny jest programator SWD (np. J-Link) i otwarta obudowa. FreeHDS nigdy nie zapisuje bootloadera Owona ani
> rekordu egzemplarza (numer seryjny, kalibracja).

## Co jest w tym forku

- Układ flasha dla płytki V12: stage 0 pod `0x0800D000`, główny obraz pod `0x0800D800`, loadery A i B w banku 0.
  Bootloader Owona, strona flagi, rekord egzemplarza i kalibracja nigdy nie są zapisywane.
- Obsługa formatu ramki FPGA w V12 (najwyżej 8192 wpisów na ramkę) i głębokiego odczytu (rejestr `4E`, po `11=1`
  powtarzanym co 1 ms). Dekodowanie UART sprawdzone na sprzęcie.
- Pakiet pierwszej instalacji: kopia flasha danych, zapis przez SWD i droga powrotna do firmware fabrycznego
  ([hds242s/tools/first_install/INSTRUKCJA.md](hds242s/tools/first_install/INSTRUKCJA.md), po polsku).
- Notatki o mapie flasha V12.1 i formacie pakietu `Scope.upp`, emulator firmware fabrycznego.
- Nie jest przeniesiony flasher w przeglądarce (`flasher/`): odmawia pracy z V12.

Szczegóły techniczne i budowanie: [hds242s/README.md](hds242s/README.md) (po angielsku).

## Funkcje (wspólne z FreeHDS)

- **Oscyloskop:** 5 ns-10 s/dz, dwa kanały, sprzężenie DC/AC/GND, filtr 20 MHz, wyzwalanie zboczem, kursory, pomiary,
  Auto Setup, samokalibracja; dekodowanie UART, RS-232, RS-485, LIN, CAN, Modbus RTU, 1-Wire, I2C, SPI i innych.
- **Multimetr:** napięcie, prąd, rezystancja, ciągłość, dioda, pojemność, częstotliwość. Prąd nigdy nie jest wybierany
  bez Twojej decyzji.
- **Generator:** sinus, prostokąt, impuls, piła, każdy przebieg do 25 MHz (powyżej kilku MHz prostokąt, impuls i piła tracą kształt); wyjście zawsze startuje wyłączone.
- **Łączność:** polecenia SCPI jak w OpenOSC przez USB i przez BLE (mostek ESP32-C3 w obudowie).
- **Bezpieczne aktualizacje:** rezydentny loader w dwóch slotach; przerwana aktualizacja zawsze zostawia działający loader.

## Instalacja (skrót)

Pierwsza instalacja wymaga programatora SWD (np. J-Link) i otwartej obudowy. **Najpierw zrób kopię zapasową**, potem
postępuj według [instrukcji](hds242s/tools/first_install/INSTRUKCJA.md):

1. `1_backup_dataflash.sh`: kopia flasha danych.
2. `2_install.sh`: zapis FreeHDS (tylko bank 0 od `0x0800D000`).
3. `3_restore_stock.sh`: powrót do firmware fabrycznego z Twojej kopii.

Budowanie ze źródeł (CMake 3.25+, Arm GNU Toolchain 15.3.Rel2):

    cmake -S . -B build-v12 -DFREEHDS_BOARD=HDS242S_V12 && cmake --build build-v12

Dalsze aktualizacje idą przez USB lub BLE (`tools/oscupdate.py`, bez programatora).

## Dokumentacja

[docs/user-guide.md](docs/user-guide.md) (ekrany, klawisze, menu), [docs/scpi.md](docs/scpi.md) (polecenia),
[docs/development.md](docs/development.md) (budowanie i testy), [CHANGELOG.md](CHANGELOG.md),
[hds242s/docs/](hds242s/docs/) (notatki o płytce V12). Dokumentacja jest po angielsku.

## Licencja

GPL-3.0 ([LICENSE](LICENSE)), z wyjątkami opisanymi w [NOTICE.md](NOTICE.md): mostek BLE (`bridge/`, MIT), część plików
flashera (MIT), czcionki (Adobe/DEC, SIL OFL 1.1, domena publiczna) i nagłówki CMSIS (Apache-2.0, pobierane przy budowaniu).
