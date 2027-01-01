# God of War (2018) — Daedalus Android

[English](README.en.md) · [Português](README.pt-BR.md) · [Release notes v0.2.0](RELEASE_NOTES.md) · [Releases](https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/releases) · [YouTube](https://www.youtube.com/@daedalusemulator) · [♥ Donate / Apoie](https://erickmendes22.github.io/Daedalus-Emulator/)

## English

Experimental Android ARM64 port of **God of War (2018)** by [Erick Mendes · Daedalus Emulator](https://github.com/erickmendes22). The app prepares your PS4 copy on your device, runs x86-64 code through FEX on Android Bionic and renders with Vulkan.

**Android 11+ · ARM64 · Vulkan** · **v0.2.0**

Install a base PKG and its matching update, or select an extracted game. Open **Graphics** to choose the resolution, GSR2 preset, driver and visual effects. Switch between Classic and Action touch controls.

### What’s new in 0.2.0

- **Game speed and display** — Choose a game cap of 30, 40, 45, 60, 90 or 120 FPS. ZeroFG (×2, ×3 or ×4) inserts frames between rendered frames. The HUD shows a single output rate including generated frames. For example, 30 FPS with ×2 targets 60 displayed FPS while the game still renders at 30.
- **Frame pacing** — ZeroFG now smooths frame intervals to reduce uneven motion when the game’s frame time fluctuates. Output depends on device performance and display refresh rate.
- **Touch controls** — Action is the default for new installs. Its skull icon marks R3 for finishers and other contextual actions. Switch to Classic in launcher settings or in the in-game menu.
- **Interface and compatibility** — 16 new Nordic-style icons, redesigned shortcuts and support for an additional 1.00 executable. Patches are checked against the executable before use.

**Credits** — [ZeroFG](https://github.com/ZeroFGLabs/ZeroFG) — Vulkan frame generation created and maintained by [hy300leosquizz](https://github.com/hy300leosquizz-ctrl), with contributions from the ZeroFG team. Daedalus adapted the integration from its Elden Ring and The Last of Us ports.

Use your own PS4 copy with update **1.35** for `CUSA07408`, `CUSA07410`, `CUSA07411`, `CUSA07412`. A compatible **1.36** executable is also supported for `CUSA07410`. Patch compatibility depends on the executable. Game files are not included.

[Installation, graphics and credits](README.en.md) · [Report an issue](https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/issues)

## Português

Port experimental de **God of War (2018)** para Android ARM64, mantido por [Erick Mendes · Daedalus Emulator](https://github.com/erickmendes22). O app prepara sua cópia de PS4 no aparelho, executa o código x86-64 com FEX no Android Bionic e renderiza em Vulkan.

**Android 11+ · ARM64 · Vulkan** · **v0.2.0**

Instale o PKG base e a atualização da mesma região ou selecione o jogo já extraído. Em **Gráficos**, escolha a resolução, o modo do GSR2, o driver e os efeitos visuais. Para jogar por toque, escolha entre Clássico e Ação.

### Novidades da 0.2.0

- **FPS do jogo e da tela** — Escolha o limite de 30, 40, 45, 60, 90 ou 120 FPS. O ZeroFG (×2, ×3 ou ×4) intercala quadros gerados entre os renderizados. O HUD mostra um único contador com o total de quadros apresentados. Por exemplo, com 30 FPS e ×2, a meta é exibir 60 FPS enquanto o jogo continua renderizando a 30.
- **Sincronização** — O ZeroFG suaviza os intervalos entre quadros para reduzir irregularidades no movimento quando o tempo de renderização varia. A taxa de saída depende do desempenho do aparelho e da frequência da tela.
- **Controles** — Ação é o padrão em instalações novas. A caveira identifica o R3 para finalizações e outras ações contextuais. Para voltar ao Clássico, use os ajustes do launcher ou o menu durante o jogo.
- **Interface e compatibilidade** — 16 novos ícones de inspiração nórdica, atalhos redesenhados e suporte a mais um executável da versão 1.00. O app verifica a compatibilidade dos patches antes de aplicá-los.

**Créditos** — [ZeroFG](https://github.com/ZeroFGLabs/ZeroFG) — Geração de quadros em Vulkan criada e mantida por [hy300leosquizz](https://github.com/hy300leosquizz-ctrl), com contribuições da equipe ZeroFG. A integração no Daedalus foi adaptada dos ports de Elden Ring e The Last of Us.

Use sua cópia de PS4 com a atualização **1.35** para `CUSA07408`, `CUSA07410`, `CUSA07411`, `CUSA07412`. A região `CUSA07410` também aceita o executável compatível da **1.36**. A aplicação dos patches depende do executável. O APK não inclui arquivos do jogo.

[Instalação, gráficos e créditos](README.pt-BR.md) · [Relatar problema](https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/issues)

## License / Licença

[GNU GPL v2 or later / v2 ou posterior](LICENSE) · [Third-party notices / Avisos de terceiros](tools/android/bionic/NOTICE.txt)
