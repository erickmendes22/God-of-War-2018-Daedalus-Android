# God of War (2018) — Daedalus Android

[English](README.en.md) · [Português](README.pt-BR.md) · [Release notes v0.2.0](RELEASE_NOTES.md) · [Releases](https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/releases) · [YouTube](https://www.youtube.com/@daedalusemulator) · [♥ Donate / Apoie](https://erickmendes22.github.io/Daedalus-Emulator/)

Port experimental de **God of War (2018)** para Android ARM64, mantido por [Erick Mendes · Daedalus Emulator](https://github.com/erickmendes22). O app prepara sua cópia de PS4 no aparelho, executa o código x86-64 com FEX no Android Bionic e renderiza em Vulkan.

## Requisitos e compatibilidade · v0.2.0

**Android 11+ · ARM64 · Vulkan**

Use sua cópia de PS4 com a atualização **1.35** para `CUSA07408`, `CUSA07410`, `CUSA07411`, `CUSA07412`. A região `CUSA07410` também aceita o executável compatível da **1.36**. A aplicação dos patches depende do executável.

## Instalação

1. Instale o APK assinado. Se já joga no aparelho, exporte seus saves em **Arquivos** antes de atualizar.
2. Escolha **Instalar PKG** e selecione o PKG base no armazenamento local. Escolha onde guardar o jogo. O app cria a pasta `GOW 18` automaticamente. Se ela já contiver arquivos, selecione o jogo existente ou outro local.
3. Ao concluir, toque em **Instalar atualização PKG** e selecione o pacote da mesma região. A atualização substitui os arquivos correspondentes na pasta do jogo. Se escolher **Agora não**, você pode voltar à aba **Arquivos** depois.
4. Abra **Gráficos**, escolha a resolução e inicie o jogo. Comece em 720p com o driver automático.

**Já extraiu o jogo?** Use **Selecionar pasta** e indique a pasta que contém `eboot.bin`, `sce_sys`, `sce_module` e os dados do jogo. Nesse caso, pule a instalação do PKG base.

## Recursos

- **Gráficos** — 360p, 480p, 540p, 720p e 1080p, Snapdragon GSR2 opcional e tela cheia.
- **FPS do jogo e da tela** — Escolha o limite de 30, 40, 45, 60, 90 ou 120 FPS. O ZeroFG (×2, ×3 ou ×4) intercala quadros gerados entre os renderizados. O HUD mostra um único contador com o total de quadros apresentados. Por exemplo, com 30 FPS e ×2, a meta é exibir 60 FPS enquanto o jogo continua renderizando a 30.
- **Sincronização** — O ZeroFG suaviza os intervalos entre quadros para reduzir irregularidades no movimento quando o tempo de renderização varia. A taxa de saída depende do desempenho do aparelho e da frequência da tela.
- **Controles** — Ação é o padrão em instalações novas. A caveira identifica o R3 para finalizações e outras ações contextuais. Para voltar ao Clássico, use os ajustes do launcher ou o menu durante o jogo.
- **Interface e compatibilidade** — 16 novos ícones de inspiração nórdica, atalhos redesenhados e suporte a mais um executável da versão 1.00. O app verifica a compatibilidade dos patches antes de aplicá-los.
- **Qualidade visual** — Detalhe dos modelos, filtragem de texturas, sombras, névoa, reflexos, oclusão de ambiente e profundidade de campo.
- **Vulkan** — Driver do sistema, Turnip R73 integrado para GPUs Adreno compatíveis e importação de drivers em ZIP nos aparelhos com suporte.
- **Gerenciamento do jogo** — Instalação local de PKG, atualização na mesma pasta, seleção de jogo já extraído e importação e exportação de saves.
- **Ferramentas** — Preparação offline de shaders, HUD de desempenho configurável e exportação de logs de diagnóstico.

## Resolução e GSR2

| Saída | Modos disponíveis |
| --- | --- |
| 360p / 480p / 540p | Sem GSR2 |
| 720p | Desativado, Ultra qualidade, Desempenho |
| 1080p | Desativado, Qualidade, Desempenho |

A resolução de saída define os modos que aparecem. As alterações entram em vigor ao iniciar o jogo. O limite de FPS não garante que o aparelho mantenha essa taxa.

## Diagnóstico

A primeira visita a uma área pode apresentar travadas durante a compilação de shaders. A preparação offline fica em **Gráficos**. Se o problema persistir, [relate o caso](https://github.com/erickmendes22/God-of-War-2018-Daedalus-Android/issues) com o aparelho, versão do Android, driver, região, versão do jogo e passos para reproduzir. Use **Arquivos** para exportar o diagnóstico e mantenha logs, shaders e arquivos do jogo privados.

## Compilação

O [fluxo do launcher](.github/workflows/launcher.yml) reutiliza o runtime assinado, verifica os arquivos nativos byte a byte e testa a interface no emulador. A [assinatura](.github/workflows/sign.yml) usa a chave do projeto no GitHub Actions. Se o código nativo mudar ou o artefato expirar, gere uma nova base com o [fluxo Bionic](.github/workflows/bionic-apk.yml) e atualize as referências do launcher.

## Créditos

- [ZeroFG](https://github.com/ZeroFGLabs/ZeroFG) — Geração de quadros em Vulkan criada e mantida por [hy300leosquizz](https://github.com/hy300leosquizz-ctrl), com contribuições da equipe ZeroFG. A integração no Daedalus foi adaptada dos ports de Elden Ring e The Last of Us.
- [Daedalus · GOW 2018](https://github.com/erickmendes22/gow3_android_daedalus_fork/tree/a787280a99171f16abb3cbfae5948749dcc64c6b) · [FEX-Emu](https://github.com/FEX-Emu/FEX) · [Mesa / Turnip](https://gitlab.freedesktop.org/mesa/mesa) · [Qualcomm GSR2](android-launcher/app/src/main/assets/licenses/Snapdragon-GSR2.txt).
- [illusion & TL431](https://github.com/illusionyy/PS-Game-Patch/blob/main/patches/xml/GodOfWar-Orbis.xml) — FPS, TAA, resolução.
- [vjt](https://github.com/vjt/shadPS4) — CUSA07410. [Bachata S4](https://github.com/JICA98/Bachata-S4) — GodOfWar2018.xml, CUSA07408.
- [TLOU Remastered](https://github.com/erickmendes22/tlou-remastered-android) · [Driveclub](https://github.com/erickmendes22/driveclub-recomp-Arm64-Aot-) · [GOW2018.md](GOW2018.md).

- **erickmendes22 / Daedalus Emulator** — manutenção desta fork e adaptações para Android.
- **[zFitness/gow3_android](https://github.com/zFitness/gow3_android)** — projeto Android usado como base.
- **[ducvd89/Bloodborne-Android](https://github.com/ducvd89/Bloodborne-Android)** — infraestrutura Android/Bionic adaptada para o carregamento de drivers Vulkan, apresentação por AHardwareBuffer, preparação nativa e compilação de dependências.
- **[FelipePrado0/gow3_pc](https://github.com/FelipePrado0/gow3_pc)** e **[R-V-L/gow3_pc](https://github.com/R-V-L/gow3_pc)** — projetos de origem e melhorias do port.
- **[deadinside28/bloodborne_pc](https://github.com/deadinside28/bloodborne_pc)** — projeto que fundamentou a cadeia de ports.
- **[cuesta4/shadPS4](https://github.com/cuesta4/shadPS4)** e **[equipe do shadPS4](https://github.com/shadps4-emu/shadPS4)** — renderizador e correções gráficas.
- **[fexdroid](https://github.com/cobrabm12/fexdroid)** — infraestrutura Android utilizada pelo projeto de origem.
- **kvicken, cuesta4 e illusion0001** — patches e trabalhos que deram origem às adaptações de resolução, texturas, vídeos e taxa de quadros.
- **[Alpish08/gow3_android_daedalus_fork](https://github.com/Alpish08/gow3_android_daedalus_fork)** — implementação de referência para uniform buffers (UBO) de leitura dos shaders, adaptada a partir do [commit 8290c9f](https://github.com/Alpish08/gow3_android_daedalus_fork/commit/8290c9faa91e6997439fa6e5592e87570cd0bce6).
- **[contatg/PistonPort-Android](https://github.com/contatg/PistonPort-Android)** — port de referência para melhorias de desempenho na Mali, especialmente indexação de shaders sob demanda e carregamento tardio de metadados de shaders compatíveis.
- **[JICA98/Bachata-S4](https://github.com/JICA98/Bachata-S4)** e **[zenithblue-oss/shadps4-arm64](https://github.com/zenithblue-oss/shadps4-arm64)** — referências de compatibilidade Mali/PanVK, incluindo alternativas de descriptor sets, operações de imagem e gerenciamento de recursos dos shaders.
- **StevenMXZ, WinNative-Emu e colaboradores do Mesa/Turnip** — drivers integrados e respectivas correções.

Mais atribuições estão nos [avisos do runtime Bionic](tools/android/bionic/NOTICE.txt) e nas licenças dos componentes utilizados.

## Licença

**GNU GPL v2 ou posterior.** Consulte [LICENSE](LICENSE). Os componentes de terceiros mantêm suas respectivas licenças.

Nenhum arquivo do jogo é distribuído. Este projeto não é afiliado à Sony Interactive Entertainment ou ao Santa Monica Studio.
