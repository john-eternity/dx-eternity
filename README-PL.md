<p align="center">
  <img src="assets/new-splash2.png" alt="Eternity Splash" width="70%">
</p>

# DX:Eternity
Zbudowany na silniku [DevilutionX](https://github.com/diasurgical/devilutionX), **Eternity** to dodatek do Diablo, który robi *Hellfire* jak należy i idzie znacznie dalej. Zamiast wycinać dziwaczne elementy z Hellfire, przenosi jego dobre części do podstawowego Diablo. Bez zbędnych zapychaczy, wprowadza większą różnorodność, nowe efekty wizualne oraz nowoczesny dźwięk, zachowując przy tym tempo i klimat oryginału.

---

## Główne cechy


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Zamknięty serwer (hybrydowy serwer pośredniczący – w trakcie rozwoju)
Lekki, zamknięty serwer stworzony w celu wyeliminowania edycji zapisów, kopiowania przedmiotów (dupingu) oraz zhakowanych łupów. Twój komputer odpowiada za uruchamianie gry, podczas gdy serwer przechowuje postacie, losuje wszystkie łupy, synchronizuje tryb wieloosobowy i w czasie rzeczywistym sprawdza obecność oszustw. <details> <summary><b>Więcej</b></summary>

- Postacie są przechowywane na serwerze
- Śledzi złoto i przedmioty w ekwipunku, skrytce i na innych postaciach w czasie rzeczywistym, aby blokować duping
- Łupy losuje serwer, więc gracze nie mogą tworzyć ani fałszować przedmiotów
- Asortyment sprzedawców i naprawy przedmiotów są sprawdzane i przetwarzane przez serwer
- Płynna rozgrywka do ~200 ms pingu
- Wykrywa niemożliwe obrażenia, nierealistyczne czasy zabijania bossów i pomijane poziomy podziemi
- Stale śledzi prędkość chodzenia i pozycję, aby wyłapywać teleportację i hacki desynchronizacji
</details>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pogoda w Tristram
- Deszcz, padający śnieg oraz unoszące się w powietrzu cząsteczki popiołu w całym mieście
- Cykl dnia i nocy

<div align="center">
<img src="assets/ss-twn-rain.png" width="24%" alt="Deszcz w Tristram"><img src="assets/ss-twn-snw.png" width="24%" alt="Śnieg w Tristram">
</div>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowe palety kolorów podziemi
- Nowe palety kolorów dla każdego poziomu podziemi losowane z ręcznie przygotowanej puli.
- Zaadaptowane i zintegrowane z [DevilutionXRandomizer](https://github.com/stoffelkopf/DevilutionXRandomizer) autorstwa **stoffelkopf**.

<p align="center">
<img src="assets/ss-caves1.png" width="24%" alt="Jaskinie">
<img src="assets/ss-crypt.png" width="24%" alt="Krypta">
<img src="assets/ss-hell1.png" width="24%" alt="Piekło">
</p>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Zintegrowany Ul (The Hive) i Krypta (The Crypt)
Podziemia z *Hellfire* zostały wbudowane bezpośrednio w labirynt:
- **Ul (The Hive):** Dostępny przez schody w dół na **12. poziomie Jaskiń**.
- **Krypta (The Crypt):** Dostępna przez schody w górę na **14. poziomie Piekła**.
- Kreskówkowe potwory z *Hellfire* zostały zastąpione odpowiednikami z D1, przy jednoczesnym zachowaniu ich ataków i zaklęć.
- Czyste tabele łupów i afiksów z podstawowego Diablo I.
---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Poziom trudności Udręka (Torment) i Przedmioty Wyższej Jakości (Superior)
- **Poziom trudności Udręka:** Odblokowywany po pokonaniu Diablo na trudności Piekło.
- **Przedmioty Wyższej Jakości:** Dostępne wyłącznie na Udręce, losujące statystyki o 30% wyższe niż przedmioty magiczne.
---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pogromczyni (Slayer) i Mnich
Wycięty z *Hellfire* Barbarzyńca wykorzystujący przemalowany model Łotrzycy, przerobiony na wojowniczkę walczącą bronią dwuręczną:
- Wysokie limity Siły (STR) i Witalności (VIT), umiarkowana Zręczność (DEX) oraz bazowy limit Magii wynoszący 0.
- Zyskuje `+VIT/2` do Klasy Pancerza (AC) oraz `+STR/5` do Celności (To-Hit) przy użyciu broni dwuręcznej.
- Zyskuje pasywnie +1 AC na poziom, +1% odporności na wszystko co 4 poziomy oraz wyższy próg odzyskiwania równowagi (`Poziom + (STR + VIT)/8`).
- Umiejętność aktywna – **Adrenalina** (zastępuje Szał, szczegóły poniżej).

Dostępny jest też **Mnich**, zbalansowany pod podstawowe Diablo.

<div align="center">
<img src="assets/ss-slayer.png" width="24%" alt="Pogromczyni">
</div>

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Przerobione umiejętności klasowe (w trakcie prac)
Aktywne umiejętności z czasem odnowienia (cooldownem) i kołowymi licznikami na HUD-zie. **Moc i czas odnowienia skalują się wykładniczo** wraz z poziomem, zaczynając od 10-minutowego czasu odnowienia i przyspieszając po 34. poziomie w kierunku gry końcowej (20–25 s odnowienia na 50. poziomie, liczone od zakończenia działania efektu):
| Klasa | Umiejętność | Czas trwania / CD | Efekty |
| :--- | :--- | :--- | :--- |
| **Wojownik** | **Bastion** *(Naprawa)* | 10s / 25s | +40% AC, +25% odporności na wszystko (limit 85%), -30% otrzymywanych obrażeń, odbija `2×Poziom` obrażeń w zwarciu |
| **Łotrzyca** | **Sokole Oko** *(Rozbrajanie)* | 10s / 22s | Przeszywające strzały, 35% szansy na cios krytyczny (2× obrażenia fizyczne), +50 do Celności, szybsze strzelanie z łuku; pułapki rozbrajają się pasywnie |
| **Czarownik** | **Przypływ Mocy** *(Ładowanie)* | 8s / 25s | +3 do wszystkich poziomów zaklęć, -50% kosztu many, szybsze rzucanie zaklęć, obniża odporności potworów z niewrażliwością do 75% |
| **Mnich** | **Wewnętrzne Skupienie** *(Przeszukiwanie)* | 10s / 22s | Unik bez broni/z kosturem, większa szybkość ataku i chodzenia, wykradanie życia i many |
| **Pogromczyni** | **Adrenalina** *(Szał)* | 12s / 20s | `+1.5×Poziom` STR i VIT, `+1×Poziom` DEX, szybsze chodzenie (+35%), niewrażliwość na utratę równowagi (hit-recovery) |

---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowoczesny dźwięk (poprzez OpenAL + EFX)
- Dźwięk przestrzenny z obsługą głośników wielokanałowych i słuchawek (HRTF).
- Indywidualny pogłos (reverb) dla każdego podziemia.

---

### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Nowe przedmioty unikatowe
**Diablo** na poziomach trudności Piekło i Udręka upuszcza nowe ~~legendarne~~ unikatowe bronie (do zbalansowania):

| Przedmiot | Baza | Statystyki i mechaniki |
| :--- | :--- | :--- |
| **Kadi's Fury** | Szeroki miecz | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+25–50 Obrażeń od Błyskawic (nie do zablokowania odpornością)`, `Niezniszczalny`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Najszybsze chodzenie}$ |
| **Omen** | Kostur | `+2 do wszystkich poziomów zaklęć`, `+40 do Magii`, `+80 do Maksymalnej Many`, `Obrażenia zmniejszone o 8`, `-50 do Klasy Pancerza`, `Odporność na wszystko: -30%`, $\color{yellow}\text{10\\% szansy przy trafieniu na wyzwolenie Apokalipsy}$ |
| **Loxley** | Długi łuk bojowy | `Odrzuca cel`, `+40 do Zręczności`, `+30 do Maksymalnych Obrażeń`, `Wykrada 5% Many (działa przy atakach dystansowych)`, `-40% Promienia Światła`, `-50 do Maksymalnego Życia`, $\color{yellow}\text{15\\% szansy na uwolnienie kałuży kwasu przy trafieniu}$ |
| **Worldbreaker** | Wielki topór | `+100% do Celności`, `+200% Obrażeń`, `+50 do Witalności`, `Szybki Atak`, `Odporność na wszystko: -30%`, $\color{yellow}\text{Atak obszarowy 360 stopni w sąsiednie cele; 10\\% szansy na krótką nowę Kamiennej Klątwy}$ |
| **Serenity** | Kostur bojowy | `+100% do Celności`, `+175% Obrażeń`, `Najszybszy Atak`, `+30 do Zręczności`, `Wykrada 5% Życia`, `Odporność na wszystko: -30%`, $\color{yellow}\text{15\\% szansy przy trafieniu na wyzwolenie wybuchu Błysku (Flash)}$ |
---


### <img src="assets/penta.png" alt="Pentagram Icon" align="absmiddle"> Pozostałe zmiany

- Przywraca losowe efekty dźwiękowe chodzenia, oryginalnie zakomentowane w kodzie źródłowym Blizzard North z 1996 roku.
- Wycisza wyskakujące monologi Plugawiciela (Defiler) po wejściu do Ula.
- Zabicie Diablo w trybie dla jednego gracza powoduje wypadnięcie pełnego łupu z bossa i pozostawia grę otwartą.
- Miejskie skróty do wszystkich podziemi są odblokowane od początku kampanii dla jednego gracza na poziomach trudności Koszmar i Piekło.

```
