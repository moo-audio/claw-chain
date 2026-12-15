# Moo Mother Ducker Pro

**Band-limited sidechain ducker ("spacer") for Akai MPC, by Moo.**
Put it on two tracks: the key track in **Source** mode, the track that should make room in **Target** mode.
Only the **Low…High** band of the target is pushed down while the key plays: the bass makes room for the kick,
the pad makes room for the vocal, without pumping the whole track.

Built with the official [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (v1.2).
Runs on standalone MPCs (MPC OS 3.10.1+), in MPC 3 desktop (3.10.2+, desktop plugin testing officially from 3.11),
and as Knob FX on the MPC Sample.

![Target](docs/screen-target.png)

---

## Как это работает

У эффектов на MPC только 2 входа: отдельного sidechain-входа нет. Поэтому плагин работает **парой инстансов**:

| Трек | Mode | Что делает |
|---|---|---|
| Кик / вокал (ключ) | **Source** | Пропускает свой звук без изменений и отправляет его (моно) в общий «линк» 1–8 |
| Бас / пэд (цель) | **Target** | Слушает Source с тем же **Link** и приглушает у себя только полосу **Low…High** |

Оба инстанса живут в одном процессе MPC и обмениваются звуком через общую память (lock-free кольцевой буфер,
один писатель — много читателей). Можно держать до 8 независимых пар (Link 1…8), а один Source может давить
сразу несколько Target'ов с тем же Link.

Сигнальная цепь Target:

```
key (из линка) -> HP@Low -> LP@High -> огибающая (Attack/Release)
               -> (уровень - Threshold) x Amount, не глубже Max Cut  = подавление

свой вход -> кроссовер LR4 @Low  -> LOW  ------------------ allpass@High -+
                                -> REST -> LR4 @High -> MID x подавление -+-> Output
                                                     -> HIGH -------------+
```

Кроссоверы Linkwitz-Riley суммируются в плоскую АЧХ, поэтому без подавления Target прозрачен
(проверено тестом: отклонение < 0.1 dB), а при подавлении режется только выбранная полоса.

## Экран

Все контролы на одной странице, по колонкам Q-Link: **Setup** (Mode, Link, Listen, Output), **Band** (Low, High,
Amount, Max Cut), **Dynamics** (Threshold, Attack, Release, Meters) и дисплей справа.

![Source](docs/screen-source.png)

- **Ducked band** — шкала 20 Гц…20 кГц; подсвеченная полоса между ручками — то, что будет подавляться.
  Двигается вместе с Low/High.
- **KEY** — уровень ключа в полосе (в режиме Source — уровень входа), −60…0 dB.
- **CUT** — сколько dB срезается прямо сейчас, 0…24 dB.
- **Status** — No Source / Linked / Sending / Link Busy.

KEY, CUT и Status — «живые» параметры: плагин сам обновляет их ~15 раз в секунду, а картинки на экране следуют
за ними.

### Страница SPECTRUM — живой спектр

![Spectrum](docs/screen-spectrum.png)

16 полос от 20 Гц до 20 кГц, ~15 обновлений в секунду:

- **столбики** — цель **после** подавления; внутри Low…High они подсвечены;
- **белый контур** — цель **до** подавления: когда ключ давит, контур остаётся наверху, а столбик проседает —
  видно, сколько и где вырезано;
- **зелёная линия** — спектр ключа (с дорожки Source);
- **линейка сверху** — границы полосы Low/High; слева ручки Low, High, Amount, Max Cut.

В режиме Source страница показывает только спектр своего звука (зелёные линии).

Как это сделано: у плагинов MPC нет своего окна, экран — это JSON и картинки, привязанные к параметрам. Плагин
каждые ~1/15 с делает FFT на 2048 точек ключа, своего входа и выхода, раскладывает в 16 полос и пишет результат
в 48 служебных параметров (`Key 1…16`, `In 1…16`, `Out 1…16`). Каждый столбик на экране — картинка-«плёнка»,
которая следует за своим параметром. Шкала с наклоном +3 dB/окт (как у большинства анализаторов), 24 ступени
по 2.75 dB. FFT разбит на части по 2 прохода на аудиоблок, чтобы ни один блок не получал всю работу сразу.

## Параметры

| # | Параметр | Диапазон | Назначение |
|---|---|---|---|
| 0 | Output | −24…+12 dB | Выходной уровень трека |
| 1 | Amount | 0…100 % | Насколько сильно ключ давит полосу (dB подавления на dB превышения порога) |
| 2 | Max Cut | 0…24 dB | Максимальная глубина подавления |
| 3 | Threshold | −60…0 dB | Уровень ключа (в полосе), с которого начинается подавление |
| 4 | Low | 20 Гц…20 кГц | Нижняя граница подавляемой полосы |
| 5 | High | 20 Гц…20 кГц | Верхняя граница (минимум 1/3 октавы выше Low) |
| 6 | Attack | 0.5…100 ms | Скорость реакции на ключ |
| 7 | Release | 10…1000 ms | Скорость восстановления |
| 8 | Listen | Off / Band / Key | Band — слушать только подавляемую полосу цели; Key — слушать отфильтрованный ключ |
| 9 | Mode | Target / Source | Роль этого инстанса |
| 10 | Link | 1…8 | Номер пары: Source и Target с одним номером связаны |
| 11 | Meters | Off / On | Обновлять ли живые индикаторы и спектр (Off — экономит CPU) |
| 12–14 | Key Level, Reduction, Status | — | Индикаторы (только чтение) |
| 15–62 | Key 1…16, In 1…16, Out 1…16 | — | Живой спектр (только чтение; плагин пишет их сам) |

Пресеты (меняют только параметры 0–8, Mode/Link не трогают): Make Room, Kick vs Bass, Vocal Space, Snare Pocket,
Hat Hole, Full Pump, Gentle Glue.

**MPC Sample (Knob FX):** ручки — Amount, Low, High; SHIFT + ручки — Max Cut, Release, Mode.

## Быстрый старт на MPC

1. Трек с киком → Insert FX → External Plugins → **Moo Mother Ducker Pro** → Mode: **Source**, Link 1.
2. Трек с басом → тот же плагин → Mode: **Target**, Link 1. Статус должен стать **LINKED**.
3. Пресет **Kick vs Bass** (Low 30 Гц, High 220 Гц) — бас уступает место кику.
4. **Listen: Band** — слышно, какую часть баса вы подавляете; **Listen: Key** — что слышит детектор.
5. Подстройте Threshold так, чтобы CUT доходил до нужной глубины на ударах кика.

---

## Сборка

```
git clone --recurse-submodules https://github.com/<you>/moo-mother-ducker-pro.git
cd moo-mother-ducker-pro
```

Windows (PowerShell):

```powershell
.\scripts\build.ps1
```

macOS / Linux:

```
./scripts/build.sh
```

Нужен только Python 3.9+; компилятор Zig SDK скачает сам при первой сборке. Скрипт собирает плагин для
32/64-bit MPC и для MPC desktop (Windows x64/ARM64, macOS Intel/Apple Silicon), прогоняет симулятор хоста SDK
и двухинстансный тест линка (`tests/link_test.cpp`).

Результат: `build/Moo - VST - Moo Mother Ducker Pro/` — эту папку копируют в `VST2 Plugins`.

Картинки экрана рисует `art.py` (нужен Pillow: `pip install Pillow`); PNG уже лежат в `assets/`, для сборки
они не перерисовываются.

`patches/sdk-host-sim-windows-getline.patch` — маленькая правка SDK 1.2: его симулятор хоста не компилируется на
Windows (POSIX `getline`), из-за чего сборка не могла сгенерировать экран плагина. `build.ps1` применяет её сам.

## Тестирование в MPC 3 Desktop (3.11) без железа

С MPC 3.11 desktop-версия грузит плагины, собранные этим SDK, — можно проверить всё на компьютере до переноса на MPC.

1. Соберите (см. выше) и установите на этот компьютер:
   ```powershell
   .\scripts\build.ps1 -Install
   ```
   Плагин попадёт в `Документы\MPC 3\VST2 Plugins\Moo - VST - Moo Mother Ducker Pro`.
   (Вручную: скопировать папку из `build\` туда же.)
2. Если MPC 3 открыт: **Tools > Rescan 'External' Plugins**. Если закрыт — плагин появится при следующем запуске.
   В desktop переключателя External Plugin Support нет, плагины видны всегда.
3. Создайте две дорожки: на одной кик/лупа барабанов, на другой бас или пэд.
4. На первой: Insert → **External Plugins → Moo Mother Ducker Pro**, Mode **Source**.
   На второй: тот же плагин, Mode **Target**, Link тот же. Статус → **LINKED**, на CUT видно подавление.
5. Проверьте Listen: Band / Key, пресеты, сохранение и повторное открытие проекта.
6. После пересборки: на Windows загруженную DLL заменить нельзя — закройте проект (или MPC 3),
   переустановите, затем уберите и снова добавьте плагин на трек.

Что проверить именно в desktop (на компьютере это не проверить ничем другим):
- **двигаются ли индикаторы KEY / CUT / Status** во время воспроизведения. Если нет — хост MPC не перерисовывает
  параметры, которые плагин меняет сам; тогда полоса и ручки работают, а индикаторы стоят;
- **не пишутся ли индикаторы в автоматизацию** при записи с автоматизацией. Если пишутся — выключите **Meters**
  в колонке DYNAMICS (подавление продолжит работать).

На железе MPC: MPC OS 3.10.1+, **Preferences → Enhancements (Beta) → Enable Enhancements** и
**External Plugin Support**; папку плагина — в `VST2 Plugins` в корне USB/SD-накопителя
(или по сети: `python sdk/tools/mpc_remote.py add .` в developer mode).

## Ограничения (честно)

- **Задержка ключа до одного блока** (128 сэмплов по умолчанию ≈ 3 мс): треки обрабатываются по очереди,
  и если Target обработан раньше Source, он видит ключ предыдущего блока. На слух при Attack ≥ 1 ms незаметно.
- Один Source на Link. Второй Source с тем же Link показывает **Link Busy** и не отправляет.
- Если Source удалён или в bypass, Target через ~0.25 с перестаёт давить и показывает **No Source**.
- Одна полоса, не многополосный спектральный режим как в Trackspacer.
- Индикаторы на экране квантованы: полоса — 64 положения на 3 декады, метры — 25 шагов, спектр — 16 полос × 24 ступени.
- Нижние полосы спектра (20–50 Гц) грубые: у FFT на 2048 точек шаг 21.5 Гц.
- 48 служебных параметров спектра видны в списках автоматизации MPC; трогать их бессмысленно — плагин сразу
  перезапишет. Если они пишутся в автоматизацию, выключите **Meters**.
- CPU: 22 biquad-фильтра на сэмпл в Target плюс спектр: ~0.4 % ядра на десктопе (0.26 % с Meters Off);
  рассчитано на 32-bit MPC, но на старых моделях проверьте нагрузку в MPC (CPU-метр) с двумя-тремя инстансами.

## Лицензия

MIT (см. `LICENSE`). Собрано на MPC Plugin SDK (MIT, © inMusic Brands). Код VST SDK Steinberg не используется.
DSP (RBJ biquads, Linkwitz-Riley) — из `framework/dsp` SDK и общеизвестных формул.
