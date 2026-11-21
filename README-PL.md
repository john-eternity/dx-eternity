<p align="center">
  <img src="assets/new-splash2.png" alt="Eternity Splash" width="70%">
</p>

# DX:Eternity
Zbudowany na silniku [DevilutionX](https://github.com/diasurgical/devilutionX), **DX:Eternity** to *Hellfire* zrobione jak należy. Zamiast wycinać dziwaczne elementy z Hellfire, przenosi jego dobre części do podstawowego Diablo. Bez zbędnych zapychaczy i dorabianych grafik, wprowadza większą różnorodność, nowe efekty wizualne oraz nowoczesny dźwięk, zachowując przy tym tempo i klimat oryginału.

---

## Główne cechy


### Zamknięty serwer (Closed Realm – w trakcie rozwoju)
Lekki, zamknięty serwer stworzony w celu wyeliminowania edycji zapisów, kopiowania przedmiotów (dupingu) oraz zhakowanych łupów. Twój komputer odpowiada za uruchamianie gry, podczas gdy serwer przechowuje postacie, losuje wszystkie łupy, synchronizuje tryb wieloosobowy i w czasie rzeczywistym sprawdza obecność oszustw. 
<details>
<summary><b>Więcej</b></summary>

- Zero lokalnych plików zapisu. Postacie są zapisywane bezpośrednio w bazie SQLite3 WAL, co eliminuje trainery i modyfikacje pamięci klienta.
- Skrytka konta oparta na księdze złota w czasie rzeczywistym i atomowych kontrolach anty-dupe między ekwipunkiem, skrytką i innymi postaciami.
- Łupy po stronie serwera (Server-Authoritative Drops): Losowanie łupów z potworów i skrzyń odbywa się po stronie serwera przy użyciu chronionego RealmSecretSalt, co uniemożliwia wstrzykiwanie i fałszowanie dropów.
- Autorytatywne RPC sklepów: Asortyment sprzedawców, naprawy przedmiotów i eliksiry statystyk za 100k są generowane i rozliczane z walidacją RPC po stronie serwera.
- Absorbuje jitter sieciowy ~200 ms wraz z nieblokującymi, asynchronicznymi kolejkami łupów, aby wyeliminować przycięcia na niestabilnych łączach.
- Serwer egzekwuje ścisłe limity obrażeń pojedynczego trafienia, stałego DPS-u, minimalnego czasu zabicia bossa (TTK) oraz topologiczne bramki progresji podziemi.
- Kontrole kadencji prędkości kafelków (Tile-Velocity Cadence Checks): Ciągła weryfikacja ruchu porównuje znaczniki czasu pakietów z dozwolonymi limitami poruszania się po siatce, natychmiast neutralizując teleportację i exploity desynchronizacji.
- Atestacja pamięci w czasie rzeczywistym (Runtime Memory Attestation): Okresowe skany wycinków pamięci RAM klienta pod kątem zmodyfikowanych tabel głównych, sprzętowych punktów przerwania, hooków Cheat Engine oraz speedhacków opartych na przekłamaniu zegara (>1.20x).
</details>

---

### Pogoda i efekty środowiskowe
- **Tristram**: Deszcz, padający śnieg oraz unoszące się w powietrzu cząsteczki popiołu w całym mieście.
- **Interaktywna mgła przy ziemi**: Wolumetryczna mgła reagująca na ruch (w trakcie prac).

<p align="center"><img src="assets/ss-twn-rain.png" width="24%" alt="Deszcz w Tristram"></p>

---

### Nowe palety kolorów podziemi
- Nowe palety kolorów dla każdego poziomu podziemi losowane z ręcznie przygotowanej puli.
- Zaadaptowane i zintegrowane z [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) autorstwa **stoffelkopf**.

<p align="center">
<img src="assets/ss-caves1.png" width="24%" alt="Jaskinie">
<img src="assets/ss-crypt.png" width="24%" alt="Krypta">
<img src="assets/ss-hell1.png" width="24%" alt="Piekło">
</p>

---

### Zintegrowany Ul (The Hive) i Krypta (The Crypt)
Podziemia z *Hellfire* zostały wbudowane bezpośrednio w labirynt:
- **Ul (The Hive):** Dostępny przez schody w dół na **12. poziomie Jaskiń**.
- **Krypta (The Crypt):** Dostępna przez schody w górę na **14. poziomie Piekła**.
- Kreskówkowe potwory z *Hellfire* zostały zastąpione odpowiednikami z D1, przy jednoczesnym zachowaniu ich ataków i zaklęć.
- Czyste tabele łupów i afiksów z podstawowego Diablo I.
---

### Poziom trudności Udręka (Torment) i Przedmioty Wyższej Jakości (Superior)
- **Poziom trudności Udręka:** Odblokowywany po pokonaniu Diablo na trudności Piekło.
- **Przedmioty Wyższej Jakości:** Dostępne wyłącznie na Udręce, losujące statystyki o 30% wyższe niż przedmioty magiczne.
---

### Klasa - Pogromczyni (Slayer)
Wycięty z *Hellfire* Barbarzyńca wykorzystujący przemalowany model Łotrzycy, przerobiony na wojowniczkę walczącą bronią dwuręczną:
- Wysokie limity Siły (STR) i Witalności (VIT), umiarkowana Zręczność (DEX) oraz bazowy limit Magii wynoszący 0.
- Zyskuje `+VIT/2` do Klasy Pancerza (AC) oraz `+STR/5` do Celności (To-Hit) przy użyciu broni dwuręcznej.
- Zyskuje pasywnie +1 AC na poziom, +1% odporności na wszystko co 4 poziomy oraz wyższy próg odzyskiwania równowagi (`Poziom + (STR + VIT)/8`).
- Umiejętność aktywna – **Adrenalina** (zastępuje Szał, szczegóły poniżej).

---

### Przerobione umiejętności klasowe (w trakcie prac)
Aktywne umiejętności z czasem odnowienia (cooldownem) i kołowymi licznikami na HUD-zie. **Moc i czas odnowienia skalują się wykładniczo** wraz z poziomem, zaczynając od 10-minutowego czasu odnowienia i przyspieszając po 34. poziomie w kierunku gry końcowej (20–25 s odnowienia na 50. poziomie, liczone od zakończenia działania efektu):
| Klasa | Umiejętność | Czas trwania / CD | Efekty |
| :--- | :--- | :--- | :--- |
| **Wojownik** | **Bastion** *(Naprawa)* | 10s / 25s | +40% AC, +25% odporności na wszystko (limit 85%), -30% otrzymywanych obrażeń, odbija `2×Poziom` obrażeń w zwarciu |
| **Łotrzyca** | **Sokole Oko** *(Rozbrajanie)* | 10s / 22s | Przeszywające strzały, 35% szansy na cios krytyczny (2× obrażenia fizyczne), +50 do Celności, szybsze strzelanie z łuku; pułapki rozbrajają się pasywnie |
| **Czarownik** | **Przypływ Mocy** *(Ładowanie)* | 8s / 25s | +3 do wszystkich poziomów zaklęć, -50% kosztu many, szybsze rzucanie zaklęć, obniża odporności potworów z niewrażliwością do 75% |
| **Mnich** | **Wewnętrzne Skupienie** *(Przeszukiwanie)* | 10s / 22s | Unik bez broni/z kosturem, większa szybkość ataku i chodzenia, wykradanie życia i many |
| **Pogromczyni** | **Adrenalina** *(Szał)* | 12s / 20s | `+1.5×Poziom` STR i VIT, `+1×Poziom` DEX, niewrażliwość na utratę równowagi (hit-recovery), szybsze chodzenie |

---


### Nowoczesny dźwięk (poprzez OpenAL + EFX)
- Dźwięk przestrzenny z obsługą głośników wielokanałowych i słuchawek (HRTF).
- Indywidualny pogłos (reverb) dla każdego podziemia.

---

### Nowe przedmioty unikatowe
**Diablo** na poziomach trudności Piekło i Udręka upuszcza następujące nowe ~~legendarne~~ unikatowe bronie (do zbalansowania):

| Przedmiot | Baza | Statystyki i mechaniki |
| :--- | :--- | :--- |
| **Kadi's Fury** | Szeroki miecz | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+25–50 Obrażeń od Błyskawic (nie do zablokowania odpornością)`, `Niezniszczalny`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Najszybsze chodzenie}$ |
| **Omen** | Kostur | `+2 do wszystkich poziomów zaklęć`, `+40 do Magii`, `+80 do Maksymalnej Many`, `Obrażenia zmniejszone o 8`, `-50 do Klasy Pancerza`, `Odporność na wszystko: -30%`, $\color{yellow}\text{10\\% szansy przy trafieniu na wyzwolenie Apokalipsy}$ |
| **Loxley** | Długi łuk bojowy | `Odrzuca cel`, `+40 do Zręczności`, `+30 do Maksymalnych Obrażeń`, `Wykrada 5% Many (działa przy atakach dystansowych)`, `-40% Promienia Światła`, `-50 do Maksymalnego Życia`, $\color{yellow}\text{15\\% szansy na uwolnienie kałuży kwasu przy trafieniu}$ |
| **Worldbreaker** | Wielki topór | `+100% do Celności`, `+200% Obrażeń`, `+50 do Witalności`, `Szybki Atak`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Atak obszarowy 360 stopni w sąsiednie cele; 10\\% szansy przy zamachu na krótką nowę Kamiennej Klątwy}$ |
| **Serenity** | Kostur bojowy | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+30 do Zręczności`, `Wykrada 5% Życia`, `Odporność na wszystko: -30%`, $\color{yellow}\text{15\\% szansy przy trafieniu na wyzwolenie wybuchu Błysku (Flash)}$ |
---


## Pozostałe zmiany

- Przywraca losowe efekty dźwiękowe chodzenia, oryginalnie zakomentowane w kodzie źródłowym Blizzard North z 1996 roku.
- Wycisza wyskakujące monologi Plugawiciela (Defiler) po wejściu do Ula.
- Zabicie Diablo w trybie dla jednego gracza powoduje wypadnięcie pełnego łupu z bossa i pozostawia grę otwartą.
- Miejskie skróty do wszystkich podziemi są odblokowane od początku kampanii dla jednego gracza na poziomach trudności Koszmar i Piekło.
