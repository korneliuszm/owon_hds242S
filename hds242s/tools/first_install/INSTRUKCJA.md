# FreeHDS na HDS242S (płytka V12): pierwsze wgranie przez J-Link

Paczka zawiera `install.bin` (FreeHDS zbudowany z `-DFREEHDS_BOARD=HDS242S_V12`), trzy skrypty i narzędzia SWD
z FreeHDS (`tools/re/mcuflash.py`, `tools/re/spiflash.py`). Wszystko idzie przez OpenOCD i Twój J-Link V9,
tak samo jak przy zgrywaniu kopii.

## Co jest zapisywane, a czego nic nie dotyka

| Zakres | Co tam jest | Zapis |
|---|---|---|
| `0x08000000`-`0x0800CFFF` | bootloader Owona | nigdy |
| `0x0800D000`-`0x0807FFFF` | aplikacja (bank 0) | kasowany i zapisywany: stage 0, FreeHDS, loadery A/B |
| `0x08080000`-`0x080FBFFF` | końcówka aplikacji stock (bank 1) | nigdy (zostaje, przydaje się przy powrocie) |
| `0x080FC000`-`0x080FFFFF` | flaga, rekord egzemplarza, kalibracja | nigdy |

Sprawdziłem w bootloaderze V12.1 (`0x08004800` i `0x08000D78`), że przy zwykłym starcie skacze on pod
`0x0800D000`, sprawdzając jedynie, czy wskaźnik stosu wskazuje RAM. CRC aplikacji nie liczy.

## Przygotowanie

1. Podłącz J-Linka do CO4 tak jak przy kopii: VTref (pin 1) do 3V3, GND (pin 4) do GND, SWDIO (pin 7) do JMS,
   SWCLK (pin 9) do CLK. RESET zostaw niepodłączony.
2. Oscyloskop ma być włączony i pracować na baterii (naładowanej co najmniej do połowy). Sondy i kabel USB
   odłącz od oscyloskopu.
3. Rozpakuj paczkę i wejdź do jej katalogu:
   `tar xzf freehds-hds242s-v12.tar.gz && cd freehds-hds242s-v12`

## Krok 1: kopia flasha danych (SPI0)

`./1_backup_dataflash.sh`

Skrypt czyta całą kość dwa razy i porównuje oba odczyty. Zapisuje plik `hds242s_v12.1_dataflash.bin`
(prawdopodobnie 8 MB), a na końcu restartuje rdzeń, więc stock uruchamia się ponownie. Potrzebuje
`arm-none-eabi-as` (pakiet binutils-arm-none-eabi, instalował go `setup_tools.sh`). Prześlij mi ten plik.
FreeHDS zapisuje we flashu danych tylko powyżej 1 MB (stock V8 trzymał wszystko poniżej 0x48000), ale z tą
kopią będziemy mieli wszystko na wypadek, gdyby stock V12 trzymał tam coś więcej.

## Krok 2: wgranie FreeHDS

`./2_install.sh`

Co się dzieje po kolei:
- skrypt sprawdza `install.bin` (sha256 i budowę obrazu: stage 0, oba sloty loadera, obraz główny, rekord commit);
- zatrzymuje rdzeń, zamraża watchdog i czyta model z `0x080FD03C` (musi być `HDS242S_1`, inaczej nic nie zapisuje);
- ustawia PA1 (podtrzymanie zasilania), robi reset samego rdzenia (bez resetu płytki);
- kasuje `0x0800D000`-`0x0807FFFF` i zapisuje 469 008 bajtów, potem czyta je z powrotem i porównuje;
- uruchamia rdzeń: bootloader, stage 0, loader A, FreeHDS.

Całość trwa około minuty lub dwóch. Na końcu powinno się pojawić:
`PASS: 469008 bytes written and verified, sha256 9f6ea861...; reset`.
Jeśli zamiast tego pojawi się FAIL, bootloader nadal jest nietknięty i wystarczy uruchomić skrypt ponownie.
Gdyby oscyloskop się wyłączył, włącz go przyciskiem: bootloader od razu uruchomi FreeHDS.

## Po starcie: co sprawdzić i co mi przysłać

1. Ekran: czy jest obraz FreeHDS i czy klawisze reagują. To pierwsze uruchomienie na tej płytce, więc ekran
   może jeszcze nie działać, a reszta tak.
2. USB: podłącz kabel. `lsusb` powinien pokazać `1209:0002 FreeHDS`, pojawi się też dysk z plikami
   `INFO.TXT` i `LOG.TXT`. Przyślij mi oba pliki.
3. SCPI (port `/dev/ttyACM0`):
   ```
   stty -F /dev/ttyACM0 raw -echo; exec 3<>/dev/ttyACM0
   for c in '*IDN?' ':DEBug:DFLASH?'; do printf '%s\n' "$c" >&3; timeout 1 head -n1 <&3; done
   ```
4. Kanał oscyloskopu z sondą (np. sygnał kalibracyjny), miernik w trybie DC V (na bateryjce), generator
   na oscyloskopie. Przyślij zdjęcia ekranów i opisz, co działa, a co nie.

Wyłączanie: przytrzymaj przycisk zasilania przez 1 s. Nie używaj resetu ani SYSRESETREQ: płytka wtedy gaśnie.

## Powrót do stock V12.1

`./3_restore_stock.sh ~/hds242s_flash.bin`  (pełna kopia 1 MB, którą mi wcześniej wysłałeś)

Skrypt sprawdza sha256 kopii (`c1b3ec08...`), czyta bank 1 i odmawia działania, jeśli ten różni się od kopii.
Potem zapisuje z kopii zakres `0x0800D000`-`0x0807FFFF` i weryfikuje go. Flaga i CRC na `0x080FC000`
pozostają nietknięte i nadal pasują do aplikacji stock, więc stock nie powinien przy starcie formatować dysku.
Zapasowa droga: przebudowany `Scope.upp` (w folderze stock-v12.1), przez dysk USB stocka.
