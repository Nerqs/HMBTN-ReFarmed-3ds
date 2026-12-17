# Harvest Moon: Back to Nature no New Nintendo 3DS / 2DS

*[English summary below](#english)*

Port não oficial e nativo de *Harvest Moon: Back to Nature* (PlayStation, USA, SLUS-01115) para o
**New Nintendo 3DS e New 2DS**. O programa original do jogo é traduzido para C por recompilação
estática e compilado para o console: não há emulador rodando o jogo, e a tela de baixo vira parte dele.

> **Nenhum arquivo do jogo está neste repositório.** Você monta o port no seu computador, a partir
> da **sua própria cópia** do jogo. Veja [Aviso legal](#aviso-legal).

| Mochila e ferramentas | Mapa com os moradores | Plantações |
|---|---|---|
| ![A fazenda na tela de cima, ferramentas e mochila na de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/mochila.png) | ![A cidade na chuva, com o mapa na tela de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/mapa.png) | ![O campo na tela de cima, o mapa das plantações na de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/plantacoes.png) |

| Moradores | Fazenda | Opções, já na tela inicial |
|---|---|---|
| ![Lista de moradores com corações e aniversários](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/moradores.png) | ![Energia, dinheiro e próximos dias](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/fazenda.png) | ![Tela inicial com as opções na tela de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/opcoes.png) |

As imagens são do emulador Azahar e ficam na release
[readme-media](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/tag/readme-media), fora do código.

## O que ele tem

- **Tela de baixo:** relógio, estação e dinheiro; ferramentas e mochila com as figuras do jogo (toque
  para trocar); mapa com os moradores; páginas de animais, plantações, pessoas e fazenda.
- **Duas ferramentas na mão:** uma no Y e outra no X.
- **Tela de cima larga** (400×240) desenhada pela placa de vídeo do console, com o 3D firme
  ("3D melhorado").
- **Opções na engrenagem**, também na tela inicial: conforto (carregar mais rápido, velocidade do
  texto, trocar A e B...), regras do jogo e trapaças. O que muda o save avisa antes e guarda uma cópia.
- **Português do Brasil** (opcional), com a tradução de fãs de GabriPires, baixada na hora de montar.
- O save fica num cartão de memória comum de PlayStation, que também funciona em emuladores.

## O que você precisa

- Um **New 3DS, New 3DS XL ou New 2DS XL** desbloqueado, com o Homebrew Launcher (por exemplo, com o Luma3DS).
  Os modelos antigos (3DS, 3DS XL, 2DS) não foram testados e devem ficar lentos demais.
- O arquivo `dspfirm.cdc` em `/3ds/` no cartão SD. Sem ele o jogo roda **sem som**. No Luma3DS: abra o
  menu Rosalina (L + ↓ + SELECT) → *Miscellaneous options* → *Dump DSP firmware*.
- A imagem do **seu disco americano** (SLUS-01115) em `.cue` + `.bin`. Outras versões não servem: a
  montagem confere os arquivos e avisa. [Detalhes do formato](README-ReFarmed.md#bring-your-own-copy) (em inglês).
- Um computador com cerca de 2 GB livres.

## Montar no Windows

1. Instale o [Python 3.8 ou mais novo](https://www.python.org/downloads/), marcando *Add python.exe to PATH*.
2. Instale o [devkitPro](https://github.com/devkitPro/installer/releases), marcando **3DS Development**.
   Deixe na pasta padrão, `C:\devkitPro`.
3. Baixe este repositório (**Code → Download ZIP**, e extraia) ou use `git clone`.
4. Copie o seu `.cue` e o seu `.bin` para a pasta `disc`.
5. Dê dois cliques em **`montar-3ds.bat`** e escolha o idioma.

Pela linha de comando:

```
python build.py --3ds --lang pt
```

Sem `--lang pt`, os textos do jogo ficam em inglês.

## Montar no Linux

Instale o Python 3.8+ e o [pacman do devkitPro](https://devkitpro.org/wiki/devkitPro_pacman), depois:

```
sudo dkp-pacman -S 3ds-dev
source /etc/profile.d/devkit-env.sh
python3 build.py --3ds --lang pt
```

A montagem no Linux ainda não foi testada neste port.

## Instalar no console

O resultado fica em `dist/3ds/`. No cartão SD, a pasta deve ficar assim:

```
/3ds/dspfirm.cdc
/3ds/hmbtn/hmbtn.3dsx
/3ds/hmbtn/texto-pt.dat      (só na versão em português)
/3ds/hmbtn/<seu jogo>.cue
/3ds/hmbtn/<seu jogo>.bin
```

Com o cartão SD no computador, a montagem também pode copiar tudo (troque `E:\` pela letra do cartão):

```
python build.py --3ds --lang pt --sd E:\
```

Depois abra o **Homebrew Launcher** e escolha *Harvest Moon BTN*. Os saves ficam em
`/3ds/hmbtn/saves/`: ao atualizar, troque só o `hmbtn.3dsx` e o `texto-pt.dat`.

### Instalar no menu HOME (opcional)

A montagem também faz um instalador, para o jogo aparecer no menu HOME com ícone próprio. Escolha "Sim"
no `montar-3ds.bat`, ou acrescente `--cia`:

```
python build.py --3ds --cia --lang pt
```

Na primeira vez ela baixa o [makerom](https://github.com/3DSGuy/Project_CTR) e o
[bannertool](https://github.com/carstene1ns/3ds-bannertool) para `deps/`. Depois:

1. Copie `dist/3ds/hmbtn.cia` para a pasta `/cias/` do cartão SD.
2. No console, abra o **FBI**, entre em *SD* > *cias* > `hmbtn.cia` e escolha *Install CIA*.

A pasta `/3ds/hmbtn/` continua necessária: o jogo instalado lê dali o disco, o `texto-pt.dat`, os saves
e as opções. O `hmbtn.3dsx` continua funcionando pelo Homebrew Launcher, com os mesmos saves. Para
atualizar, instale o novo `.cia` por cima.

O ícone (a vaquinha) e o banner são tirados do seu disco na hora da montagem; não estão no repositório.

## Controles

| Console | No jogo (PlayStation) |
|---|---|
| Direcional ou Circle Pad | andar |
| B / A | ✕ / ○ (a opção "Trocar A e B" inverte os dois) |
| Y | □: usar a ferramenta |
| X | usar a segunda ferramenta |
| L, R / ZL, ZR | L1, R1 / L2, R2 |
| START | pausar, com as páginas na tela de baixo |
| SELECT | pausar já no mapa |

Na pausa, L e R trocam de página, e na página da mochila Y e X escolhem a ferramenta de cada botão.
O menu original do jogo abre pela página da fazenda.

## Problemas comuns

- **Sem som:** falta o `dspfirm.cdc` (veja acima).
- **O jogo não acha o disco:** o `.cue` e o `.bin` precisam estar em `/3ds/hmbtn/`, e o nome do `.bin`
  deve ser o que está escrito dentro do `.cue`.
- **Travou:** ao abrir de novo, pode haver um `/3ds/hmbtn/freeze.log`. Ele ajuda a achar a causa.

Os textos da tela de baixo (menus e opções) estão só em português por enquanto.

## Aviso legal

Projeto de fãs, sem ligação com Natsume, Marvelous, Victor Interactive, Sony ou Nintendo. As marcas e o
jogo são dos seus donos. É preciso ter a sua própria cópia.

**Não compartilhe o que você montar.** O `hmbtn.3dsx` e o `hmbtn.cia` contêm o código do jogo traduzido, e o
`texto-pt.dat` e a imagem do disco contêm dados do jogo. Compartilhe só o endereço deste repositório.

## Créditos

- [HMBTN-ReFarmed](https://github.com/d4rksp4rt4n/HMBTN-ReFarmed), de d4rksp4rt4n (DarkSpartan): a base
  direta deste port, com as correções, as opções e as trapaças. O README dele está em
  [README-ReFarmed.md](README-ReFarmed.md).
- [HarvestMoonBTN-Recomp](https://github.com/GabrielBigardi/HarvestMoonBTN-Recomp), de Gabriel Bigardi:
  o projeto original de recompilação.
- [Tradução para o português](https://github.com/GabriPires/traducao-hm-btn-ptbr), de GabriPires.
- [devkitPro](https://devkitpro.org), libctru e citro3d.

Licença [MIT](LICENSE), com os avisos de copyright dos projetos de origem. Ela vale para o código deste
repositório, não para o jogo.

Detalhes técnicos do port: [docs/3DS.md](docs/3DS.md) (em inglês, como o resto do código).

---

## English

Unofficial native port of *Harvest Moon: Back to Nature* (PlayStation, USA, SLUS-01115) to the
**New Nintendo 3DS / New 2DS**, made by static recompilation on top of
[HMBTN-ReFarmed](https://github.com/d4rksp4rt4n/HMBTN-ReFarmed). The bottom screen shows the clock, the
rucksack, the map and more; the top screen is wide and drawn by the console's graphics chip.

**No game files are included.** To build it from your own USA disc image: install Python 3.8+ and
devkitPro with the 3DS packages, put your `.cue` and `.bin` into `disc/`, and run

```
python build.py --3ds
```

Copy `dist/3ds/hmbtn.3dsx` and your `.cue` and `.bin` to `/3ds/hmbtn/` on the SD card (or add
`--sd E:\` to have them copied). Add `--cia` for `hmbtn.cia`, which FBI installs on the HOME menu. Sound needs `/3ds/dspfirm.cdc`. The bottom screen's menus are in
Portuguese only for now. Please don't share what you build: it contains the game's code.
