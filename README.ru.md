<p align="center">
  <img src="media/banner.svg" width="100%" alt="Atom — живая лава между терминалами">
</p>

<p align="center">
  <b>Немного живой лавы в каждом терминале.</b><br>
  Подведи окна друг к другу — ядра соединятся, смешают цвета и начнут перетекать.
</p>

<p align="center">
  <a href="#демо">Демо</a> · <a href="#установка">Установка</a> · <a href="#запуск">Запуск</a> · <a href="README.md">English</a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Linux-Hyprland-555555?style=flat-square" alt="Linux / Hyprland">
  <img src="https://img.shields.io/badge/status-preview-777777?style=flat-square" alt="Предварительная версия">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-555555?style=flat-square" alt="Лицензия MIT"></a>
</p>

## Демо

<p align="center">
  <a href="media/demo.mp4">
    <picture>
      <source media="(prefers-reduced-motion: reduce)" srcset="media/preview.png">
      <img src="media/demo.gif" width="100%" alt="Запись рабочего стола: открытие трёх терминалов, запуск atom, соединение и разъединение окон мышью">
    </picture>
  </a>
</p>

<p align="center">
  <a href="media/demo.mp4"><b>Смотреть видео в полном качестве · 1080p / 60 кадров/с</b></a><br>
  <sub>Запись настоящего рабочего стола Hyprland. Открой терминал. Запусти atom. Подведи окна друг к другу.</sub>
</p>

## Как работает

| 01 · Открой | 02 · Запусти | 03 · Соедини |
| :--- | :--- | :--- |
| Несколько обычных окон терминала. | Введи `atom` — в каждом окне появится живое ядро. | Подведи окна друг к другу: масса соединится, цвета смешаются, по связи пройдут небольшие волны. |

Разведи окна — связь вытянется и разорвётся. Можно соединять три ядра и больше;
каждое остаётся в центре своего терминала.

У Atom отдельные реализации для трёх окружений:

- **Hyprland** — исходный нативный OpenGL-рендер композитора.
- **KDE Plasma Wayland** — нативный C++-эффект KWin 6. Рисует metaball-поле поверх сцены, не перехватывая ввод; реализация требует проверки в живой сессии Plasma.
- **bspwm/X11** — самостоятельный X11/Cairo overlay, отслеживающий заголовки и геометрию окон.

Команда `atom` определяет окружение автоматически. Флаги `-hyprland`,
`-kde` и `-bspwm` принудительно выбирают соответствующий рендер.

## Установка

Базовые зависимости: Python 3.10+ и Quickshell 0.3.2. Дополнительные пакеты
зависят от выбранного окружения.

На Arch Linux:

```sh
sudo pacman -S --needed git python quickshell
```

Для bspwm/X11 также нужны Cairo, X11, XRender, Xext, json-c, pkg-config и
компилятор:

```sh
sudo pacman -S --needed gcc pkgconf cairo libx11 libxrender libxext json-c
```

Для KDE также нужны CMake, Extra CMake Modules, Qt 6 и заголовки установленной версии KWin:

```sh
sudo pacman -S --needed base-devel cmake extra-cmake-modules qt6-base kwin vulkan-headers
```

Для Hyprland нужны сам Hyprland, его заголовки разработки и json-c:

```sh
sudo pacman -S --needed hyprland gcc pkgconf json-c
```

Склонируй репозиторий и установи команду для своего пользователя — сам установщик
не требует `sudo`:

```sh
git clone https://github.com/mannevral/Atom-kde-and-bspwm.git
cd Atom-kde-and-bspwm
./install.sh
export PATH="$HOME/.local/bin:$PATH"
atom
```

Оставь папку проекта на месте: команда `atom` ссылается на лаунчер в ней.
Если `~/.local/bin` ещё не входит в PATH, добавь строку `export` в `~/.bashrc`
или `~/.zshrc`. Установщик сохраняет существующие команды; другой каталог
можно выбрать через `./install.sh --prefix КАТАЛОГ`.

Рендер bspwm собирается при первом запуске и кэшируется. Hyprland plugin также
собирается автоматически; для предварительной сборки используй
`./bin/atom -hyprland --build`. `atom -kde` собирает нативный C++-плагин под установленную версию KWin и
устанавливает его в пользовательский каталог Qt-плагинов. При первой установке
может потребоваться перезайти в Plasma, чтобы KWin увидел новый каталог.

## Запуск

Начни с `atom` — backend будет выбран автоматически. Если нужно, его можно
указать вручную:

```sh
atom -bspwm
atom -hyprland
```

KDE-бэкенд теперь использует экспериментальный нативный эффект KWin. Он
учитывает порядок окон, притягивает ядра к ближайшим краям терминалов и смешивает
цвета всей соединённой группы. Производительность и визуальное поведение ещё
нужно проверить в конкретной сессии Plasma.

Для разных цветов запусти в отдельных окнах:

```sh
atom -c красный
```

```sh
atom -c синий
```

Подведи окна друг к другу средствами своего оконного менеджера. В bspwm
прозрачность overlay требует работающего X11-композитора, например picom.

| Цвет | Пример |
| --- | --- |
| Живая тема | `atom` |
| Название | `atom -c purple` |
| HEX | `atom -c '#d98c78'` |
| Роль темы | `atom -c cool` |

Названия цветов можно писать на русском и английском. **C** переключает роли
темы. Выход — **Q**, **Esc** или **Ctrl+C**. После обновления перезапусти Atom.

Одновременно поддерживается до **16 ядер**. Нужны отдельные локальные окна
с поддержкой заголовков OSC 2; проверено в Foot. Вкладки, tmux и SSH не
поддерживаются. KDE-эффект и bspwm-overlay используют собственные реализации
поля и пока визуально не полностью повторяют Hyprland shader.


<details>
<summary>Оформление и уменьшение анимации</summary>

По умолчанию Atom использует системную палитру Qt. Свои настройки можно задать
в `~/.config/atom/appearance.json` (или `$XDG_CONFIG_HOME/atom/appearance.json`):

```json
{
  "reducedMotion": true
}
```

Необязательный объект `palette` принимает роли `background`, `foreground`,
`accent`, `cool`, `secondary` с цветами `#RRGGBB`. Изменения применяются сразу; удаление файла возвращает системную палитру.
При ошибке сохраняется последнее корректное оформление. Цвета, явно заданные
через `-c`, не зависят от ролей темы.

</details>

<details>
<summary>Если Atom не запускается</summary>

Запускай из локального терминала. Для KDE нужен Plasma Wayland с KWin 6;
для bspwm — X11-сессия, bspwm и работающий композитор вроде picom. Для Hyprland
заголовки разработки должны совпадать с работающим композитором.
Журнал: `$XDG_RUNTIME_DIR/atom/none/overlay.log` для KDE/bspwm либо каталог
текущей сессии Hyprland.
После обновления выйди из старых экземпляров через **Q** и запусти их снова.
Если после принудительного завершения сломался ввод терминала, выполни `reset`.

</details>

---

Вдохновлён [lavat](https://github.com/AngelJumbo/lavat). Написан на Python и C++,
использует Quickshell. [Лицензия MIT](LICENSE).

Структура исходников и команды проверок — в [CONTRIBUTING.md](CONTRIBUTING.md).
