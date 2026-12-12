<p align="center">
  <img src="assets/eternity-icon.png" alt="Splash" width="40%">
</p>

# Co to jest Eternity?
_Eternity_ to dodatek do **Diablo** który przenosi dobre elementy _Hellfire_ do podstawki oraz dokłada zupełnie nowy content. Filtruje helfajerskie absurdy, dopracowuje resztę i nie psuje klimatu oryginału.

Zbudowany na silniku [DevilutionX](https://github.com/diasurgical/devilutionX).

---

### Instalacja

1. Utwórz folder `Eternity` i skopiuj do niego [legalnie zdobyte](https://www.gog.com/pl/game/diablo) pliki `DIABDAT.MPQ`, `hellfire.mpq`, `hfmonk.mpq`, `hfmusic.mpq` oraz `hfvoice.mpq`.
2. Pobierz i wypakuj zawartość [najnowszej wersji Eternity (ZIP)](https://github.com/john-eternity/dx-eternity/releases/latest) do tego folderu i uruchom `dx-eternity.exe`.
3. **IP/adres serwera:** _realm.dxeternity.net_ lub *89.144.32.160*
4. (opcjonalnie) Używaj launcher.exe do wygodnych aktualizacji i uruchamiania gry.
<details> <summary><b>Ostrzeżenia Windowsa</b></summary>
Windows oznacza ten plik .exe jako podejrzany ponieważ nie ma podpisu cyfrowego, a nie dlatego, że wykrył wirusa. Usunięcie tych 
ostrzeżeń wymaga płatnego certyfikatu. Zawsze możesz przeskanować dx-eternity.exe na https://www.virustotal.com przed uruchomieniem.

- **Windows SmartScreen („System Windows ochronił ten komputer”)**  
   Kliknij **Więcej informacji** → **Uruchom mimo to**.
   
- **Windows 11 Smart App Control**  
   Wejdź w **Zabezpieczenia systemu Windows** → **Kontrola aplikacji i przeglądarki** → **Ustawienia funkcji Kontrola aplikacji systemu Windows (Smart App Control)** → **Wyłączone**.  
   > **Uwaga:** W starszych wersjach Windows 11 wyłączenie tej funkcji jest stałe, chyba że zresetujesz lub przeinstalujesz system (nowsze aktualizacje Windows 11 z 2026 roku pozwalają włączyć ją ponownie).
<!-- - **Brakujący plik `dx-eternity.exe` po wypakowaniu?**  
   > Windows Defender (lub inny antywirus) może po cichu poddać kwarantannie niepodpisane pliki .exe przy rozpakowywaniu. Otwórz **Zabezpieczenia systemu Windows** -> **Ochrona przed wirusami i zagrożeniami** -> **Historia ochrony**, znajdź plik i kliknij **Akcje** -> **Przywróć** (lub dodaj folder `Eternity` do wykluczeń).
   -->
</details>

# Zawartość

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Zamknięty serwer (hybrydowy serwer pośredniczący)
Zamknięty serwer stworzony w celu wyeliminowania edycji zapisów, dupingu oraz zhakowanego loota. Twoja maszyna odpowiada za prowadzenie gry, a serwer przechowuje postacie, losuje loot, synchronizuje rozgrywkę i sprawdza cheaty w czasie rzeczywistym. <details> <summary><b>Więcej</b></summary>

- Śledzi złoto i przedmioty w ekwipunku, skrytce i na innych postaciach w czasie rzeczywistym, blokując dupowanie
- Asortyment vendorów i naprawy przedmiotów są sprawdzane i przetwarzane przez serwer
- Wykrywa niemożliwe obrażenia, nierealistyczne czasy zabijania i pomijane poziomy podziemi
- Nieprzerwanie śledzi prędkość chodzenia i pozycję, aby wyłapywać teleportację i hacki desynchronizacji
- Płynna rozgrywka do ~200 ms pingu
- System handlu
</details>



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pogoda w Tristram
- Deszcz, padający śnieg oraz unoszące się w powietrzu cząsteczki popiołu w całym mieście
- Cykl dnia i nocy

<div align="center">
<img src="assets/ss-twn-rain.png" width="24%" alt="Deszcz w Tristram"><img src="assets/ss-twn-snw.png" width="24%" alt="Śnieg w Tristram">
</div>



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowe palety kolorów podziemi
- Nowe palety kolorów dla podziemi losowane z ręcznie przygotowanej puli
- Zaadaptowane i zintegrowane z [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) autorstwa **stoffelkopf**

<p align="center">
<img src="assets/ss-pal-hell.png" width="18%" alt="Hell">
<img src="assets/ss-pal-hive.png" width="18%" alt="Hive">
<img src="assets/ss-pal-cave.png" width="18%" alt="Cave">
<img src="assets/ss-pal-cath.png" width="18%" alt="Cathedral">
<img src="assets/ss-pal-crypt.png" width="18%" alt="Crypt">
</p>



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Zintegrowane _Gniazdo_ i _Krypta_ oraz Andariel
Podziemia z *Hellfire* zostały wbudowane bezpośrednio w labirynt:
- Gniazdo dostępne przez schody na **poziomie 12**
- **Andariel** (toksyczny sukkub) zastępuje Na-Krula w roli bossa Krypty wraz z przywróconym, niewykorzystanym wcześniej questem
- Dwie drogi do Krypty: wejście prosto z Tristram lub skrót Piekło poz. 15 <-> Krypta poz. 4, dzięki któremu można zrobić Diablo i Andariel za jednym zamachem
- Kreskówkowe potwory z *Hellfire* zostały zastąpione wariantami z D1


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Poziom trudności Udręka (Torment) i Przedmioty Wyższej Jakości (Superior)
- Udręka – odblokowywana po pokonaniu Diablo na trudności Piekło i osiągnięciu 33. poziomu
- 10% szansy na wylosowanie przedmiotu magicznego jako $\mathbf{\color{#FFFF64}\text{Superior}}$ (gwarantowane maksymalne statystyki)




### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pogromczyni (Slayer) i Mnich
$\mathbf{\color{#C41E3A}\text{Pogromczyni}}$ to wycięty z _Hellfire_ Barbarzyńca, przerobiony na wojowniczkę z bronią dwuręczną (na recolorze Łotrzycy):
- Wysokie limity Siły i Witalności, umiarkowana Zręczność oraz bazowa Magia wynosząca 0
- Zyskuje `+VIT/2` do Klasy Pancerza oraz `+STR/5` do Celności przy użyciu broni dwuręcznej
- Zyskuje pasywnie +1% do odporności na wszystko co 4 poziomy, wyższy próg odzyskiwania równowagi `(Lvl + (STR + VIT)/8)` oraz bazowo `+Lvl / 4 do AC`
- Umiejętność aktywna – **Adrenalina** (zastępuje Szał, szczegóły poniżej)

<div align="center">
<img src="assets/ss-slayer.png" width="24%" alt="Pogromczyni">
<img src="assets/ss-slayer2.png" width="24%" alt="Pogromczyni">
<img src="assets/ss-slayer3.png" width="24%" alt="Pogromczyni">
</div>
<br>

Dostępny jest też $\mathbf{\color{#00FF98}\text{Mnich}}$, zbalansowany pod podstawowe _Diablo_.



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Przerobione umiejętności klasowe
Moc skaluje się z poziomem:
| Klasa | Umiejętność | Czas trwania / CD | Efekty |
| :--- | :--- | :--- | :--- |
| $\mathbf{\color{#C69B6D}\text{Wojownik}}$ | **Bastion** *(Naprawa)* | 10s / 25s | +35% Klasy Pancerza, +20% odporności na wszystko (limit 85%), -25% otrzymywanych obrażeń, niewrażliwość na utratę równowagi (hit-recovery) |
| $\mathbf{\color{#FFF468}\text{Łotrzyca}}$ | **Sokole Oko** *(Rozbrajanie)* | 10s / 22s | +40 do Celności dystansowej, szybszy atak, 20% szansy na cios krytyczny, przeszywające strzały, pasywne rozbrajanie pułapek |
| $\mathbf{\color{#3FC7EB}\text{Czarownik}}$ | **Przypływ Mocy** *(Ładowanie)* | 8s / 25s | +2 do wszystkich poziomów zaklęć, szybsze rzucanie zaklęć, obniża niewrażliwości do 75% odporności |
| $\mathbf{\color{#00FF98}\text{Mnich}}$ | **Wewnętrzne Skupienie** *(Przeszukiwanie)* | 10s / 22s | Szybszy atak, szybkie chodzenie, +15% szansy na unik (bez broni lub z kosturem), 4% wykradania życia przy trafieniu, 3% wykradania many przy trafieniu |
| $\mathbf{\color{#C41E3A}\text{Pogromczyni}}$ | **Adrenalina** *(Szał)* | 12s / 20s | +20% obrażeń w zwarciu, szybsze chodzenie, szybsze odzyskiwanie równowagi (hit-recovery), +5% maks. HP za każde zabójstwo w zwarciu |




### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowoczesny dźwięk
- Dźwięk przestrzenny z obsługą głośników wielokanałowych i słuchawek (HRTF)
- Dedykowany pogłos (reverb) dla każdego podziemia



### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowe przedmioty unikatowe
**Diablo** na trudności Piekło i Udręka upuszcza nowe ~~legendarne~~ unikatowe bronie (do zbalansowania):

| Przedmiot | Baza | Statystyki i mechaniki |
| :--- | :--- | :--- |
| **Kadi's Fury** | Szeroki miecz | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+25–50 Obrażeń od Błyskawic (nie do zablokowania odpornością)`, `Niezniszczalny`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Najszybsze chodzenie}$ |
| **Omen** | Kostur | `+2 do wszystkich poziomów zaklęć`, `+40 do Magii`, `+80 do Maksymalnej Many`, `Obrażenia zmniejszone o 8`, `-50 do Klasy Pancerza`, `Odporność na wszystko: -30%`, $\color{yellow}\text{10\\% szansy przy trafieniu na wyzwolenie Apokalipsy}$ |
| **Loxley** | Długi łuk bojowy | `Odrzuca cel`, `+40 do Zręczności`, `+30 do Maksymalnych Obrażeń`, `Wykrada 5% Many (działa przy atakach dystansowych)`, `-40% Promienia Światła`, `-50 do Maksymalnego Życia`, $\color{yellow}\text{15\\% szansy na uwolnienie kałuży kwasu przy trafieniu}$ |
| **Worldbreaker** | Wielki topór | `+100% do Celności`, `+200% Obrażeń`, `+50 do Witalności`, `Szybki Atak`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Atak obszarowy 360 stopni w sąsiednie cele; 10\\% szansy na krótką nowę Kamiennej Klątwy}$ |
| **Serenity** | Kostur bojowy | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+30 do Zręczności`, `Wykrada 5% Życia`, `Odporność na wszystko: -30%`, $\color{yellow}\text{15\\% szansy przy trafieniu na wyzwolenie wybuchu Błysku (Flash)}$ |
---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pozostałe zmiany

- Przywraca losowe efekty dźwiękowe chodzenia, oryginalnie zakomentowane w kodzie źródłowym Blizzard North z 1996 roku
- Przypisania klawiszy zapisują się między grami
- Opcja „Napraw założone” u Griswolda
- Wycisza powtarzający się monolog Plugawiciela (Defiler) po wejściu do Lęgowiska
- Zabicie Diablo powoduje wypadnięcie pełnego loota z bossa i pozostawia grę otwartą
- Skróty do podziemi są odblokowane dla jednego gracza na poziomach Koszmar i Piekło
