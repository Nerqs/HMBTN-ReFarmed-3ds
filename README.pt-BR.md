# Harvest Moon: Back to Nature no New Nintendo 3DS / 2DS

*[Read in English](README.md)*

Port não oficial e nativo de *Harvest Moon: Back to Nature* (PlayStation, USA, SLUS-01115) para o
**New Nintendo 3DS e New 2DS**. O programa original do jogo é traduzido para C por recompilação
estática e compilado para o console: não há emulador rodando o jogo, e a tela de baixo vira parte dele.

> **Nenhum arquivo do jogo está neste repositório.** Você monta o port no seu computador, a partir
> da **sua própria cópia** do jogo. Veja [Aviso legal](#aviso-legal).

| Mochila e ferramentas | Mapa com os moradores | Plantações |
|---|---|---|
| ![A fazenda na tela de cima, ferramentas e mochila na de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/mochila.png) | ![A cidade na chuva, com o mapa na tela de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/mapa.png) | ![O campo na tela de cima, o mapa das plantações na de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/plantacoes.png) |

| Animais | Moradores | Gostos descobertos |
|---|---|---|
| ![O afeto, a saúde e o que o cachorro precisa hoje](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/animais.png) | ![Lista de moradores com corações e aniversários](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/moradores.png) | ![Os presentes que a Karen ama, gosta ou odeia](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/gostos.png) |

| Fazenda | Opções, já na tela inicial | Save states |
|---|---|---|
| ![Energia, dinheiro e próximos dias](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/fazenda.png) | ![Tela inicial com as opções na tela de baixo](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/opcoes.png) | ![Quatro lugares para save states](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/download/readme-media/estados.png) |

As imagens são do emulador Azahar e ficam na release
[readme-media](https://github.com/Nerqs/HMBTN-ReFarmed-3ds/releases/tag/readme-media), fora do código.

## O que muda em relação ao jogo original

### A segunda tela

A tela de baixo fica sempre ligada, com a data, a hora e o dinheiro no alto. Toque nas abas de baixo, ou
aperte START para pausar e passar por elas com L e R.

- **Mochila e ferramentas.** As figuras do próprio jogo para tudo que você carrega. Toque numa ferramenta
  para pôr na mão, sem abrir o menu. Cada ferramenta mostra quanto falta para o ferreiro melhorar, o
  regador mostra a água, e a cesta quanto já tem dentro.
- **Duas ferramentas ao mesmo tempo.** Uma no Y, como no original, e outra no X. Na pausa, escolha com Y
  e X na página da mochila.
- **Mapa.** A cidade com o rosto de cada morador onde ele está agora. O SELECT pausa direto nele.
- **Animais.** Quais ainda precisam de cuidado hoje (conversa, escova, ordenha, tosa, comida), afeto,
  saúde, lã, filhote a caminho, e quantos dias de feno e ração ainda há no estoque.
- **Plantações.** O seu campo num olhar: quantos canteiros faltam regar e quantos estão maduros, com a
  conta de cada planta. *Ver mapa* abre o mapa da fazenda do próprio jogo na tela de baixo, e *Voltar*
  volta para a pausa.
- **Moradores.** Corações, aniversário, onde estão, e se você já conversou e deu presente hoje. Toque em
  um para ver os gostos descobertos: cada presente mostra o que ele acha.
- **Fazenda.** Frutas secretas, energia e cansaço, dinheiro, madeira e os outros estoques, os peixes do
  lago, e os próximos dias: festivais e aniversários. Toque num aniversário para abrir o morador.
  *Caderno* abre o menu original do jogo.
- **Baú, armário e geladeira.** Os menus deles abrem na tela de baixo: toque num item, escolha quantos e
  mova. Os botões continuam funcionando como antes.
- **Nomes e aniversário.** Um teclado de toque quando o jogo pede um nome, e um calendário com as quatro
  estações para escolher o seu aniversário.
- **Opções**, na engrenagem, também na tela inicial (abaixo).
- **Save states:** quatro lugares em Opções > Estados. Um segundo toque confirma, para nada se perder
  sem querer. Os saves do cartão de memória continuam como sempre.

### A tela de cima

- **Larga**, 400×240, desenhada pela placa de vídeo do console (PICA200).
- **3D melhorado:** cenário firme, sem o tremido do PlayStation, e cores mais suaves.
- **Movimento suave:** a câmera e o cenário andam a 60 imagens por segundo, com o jogo em velocidade total.
- **Corridas de cavalos e de cães** ocupam a tela inteira, sem esticar.

### Opções

Toda mudança em relação ao original é uma opção que você liga ou desliga. As que mudam o que fica no
save avisam antes e guardam uma cópia do cartão de memória. A maioria vem do
[HMBTN-ReFarmed](https://github.com/d4rksp4rt4n/HMBTN-ReFarmed).

<details>
<summary><b>Conforto</b>: 27 opções</summary>

| Opção | O que faz |
|---|---|
| 3D melhorado | Cenário firme, sem tremer, e cores mais suaves |
| Movimento suave | A câmera e o cenário andam suaves, a 60 imagens por segundo |
| Imagem mais nítida | Fundo sem borrar. Desligada, os contornos tremem menos, mas o fundo fica mais suave |
| Preencher as bordas | Chão no lugar do preto onde a visão larga passa do fim do lugar |
| Trocar A e B | A confirma e B cancela, também nos textos |
| Velocidade do texto | 1x é o original. Toque para mudar, até 4x |
| Volume do som | 1x é o original, até 4x. Começa em 2x |
| Janelas rápidas | Menus na hora e portas mais rápidas |
| Salvar sem perguntar | Usa direto o cartão de memória 1 |
| Cartão rápido | Menos espera ao salvar e carregar |
| Carregar mais rápido | Menos tempo no Now Loading e nas portas |
| Disco rápido | Lê o disco mais rápido ao carregar |
| Acelerar cenas | Segure START durante uma cena |
| Mochila vazia não trava | R e ZR não param você sem ter o que trocar |
| Relógio de 24 horas | 14:30 no lugar de PM 2:30 |
| Aniversários | Marcados no calendário da sua casa |
| Página de amizades | Corações da cidade, no menu do START |
| Avisos nos animais | Mostra o cuidado que falta hoje |
| Aviso de carta | Um envelope na caixa de correio |
| Aviso da TV | Lembra das compras na TV aos sábados |
| Qualidade dos ovos | Uma letra na figura: N, B ou O |
| Portas mais fáceis | Abrem mesmo sem ficar bem no meio |
| Ovos mais fáceis | Pega o ovo sem ficar bem alinhado |
| Recusar presente à toa | Só quando não mudaria nada na amizade |
| Caixa de venda maior | Item jogado perto da caixa também entra |
| Cadeira do duende | Corrige o pé cortado na casa dos duendes |
| Nomes sorteados | SELECT sugere um nome na hora de batizar |

</details>

<details>
<summary><b>Jogo</b>: 18 opções</summary>

| Opção | O que faz |
|---|---|
| Empilhar na mochila | 99 por lugar. Guarde tudo antes de desligar |
| Escolher a quantidade | Com a opção de cima: quantos mover |
| Abrir a caixa de venda | Pegue de volta o que pôs hoje |
| Comprar em quantidade | A loja pergunta quantos você quer |
| Andar nas plantações | Dá para chegar no meio do 3x3 |
| Passar pelos animais | Correndo, vacas e ovelhas não bloqueiam |
| Sino chama todos | Todos saem do celeiro, ou voltam para ele |
| Sem cão selvagem | Ele não ataca os animais à noite |
| Armário desde o começo | As caixas da primeira casa viram armário |
| Estufa resistente | Tempestades não quebram a estufa |
| Estufa maior | Mais 12 fileiras de canteiros |
| Geladeira grande | À venda na TV: mais 64 lugares |
| Escolher a construção | Você decide a ordem com o carpinteiro |
| Contratar duendes | Pagos, por uma semana ou 30 dias |
| Loja de roupas | A Anna vende macacões de 10 cores |
| Cavalos mais parecidos | Na corrida de 18 da primavera os cavalos ficam mais próximos e têm dias bons e ruins, e o favorito vence menos. As chances e os prêmios não mudam. Vem desligada |
| Pesca mais fácil | Som ao fisgar, mais tempo para puxar, menos espera e menos lixo. Vem desligada |
| Mina inteira | Beiradas e perto da escada também dão minério. Vem desligada |

</details>

<details>
<summary><b>Trapaças</b>: 6 opções</summary>

| Opção | O que faz |
|---|---|
| Energia sem fim | Você nunca cansa nem desmaia |
| Parar o relógio | O dia só passa quando você dorme |
| Mochila maior | Oito lugares. Fica no save |
| Materiais no máximo | Madeira, feno e ração: 999. Fica no save |
| Ferramentas treinadas | Nível máximo. Fica no save |
| Começar com 100.000 G | Ao entrar na fazenda. Fica no save |

</details>

Em **Sistema** dá para desligar todas de uma vez e ver um medidor de velocidade.

### E mais

- **Idiomas.** Os textos do jogo em inglês ou, se você quiser, em português do Brasil (a tradução de fãs
  de GabriPires, baixada na hora de montar). A tela de baixo acompanha: português com o jogo em
  português, inglês nos outros casos. [Para pôr outro idioma](#traduzir-a-tela-de-baixo) basta um arquivo
  de texto.
- **Menu HOME**, com ícone e banner próprios (opcional), além do Homebrew Launcher.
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

Sem `--lang pt`, os textos do jogo e da tela de baixo ficam em inglês.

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
`/3ds/hmbtn/saves/` e os save states em `/3ds/hmbtn/states/`: ao atualizar, troque só o `hmbtn.3dsx` e
o `texto-pt.dat`.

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
| Analógico direito (C-Stick) | rolar a lista da tela de baixo |

Na pausa, L e R trocam de página, e na página da mochila Y e X escolhem a ferramenta de cada botão.

## Traduzir a tela de baixo

Os textos dela ficam em [`3ds/lang/`](3ds/lang): `en.txt` (a referência, com todos os textos) e `pt.txt`.
Para outro idioma, copie o `en.txt` para um arquivo com o código do idioma (`fr.txt`, `de.txt`...),
traduza o que vem depois de cada `=` e monte com

```
python build.py --3ds --ui fr
```

O `--lang fr` também escolhe esse arquivo, quando o jogo tiver essa tradução. Mantenha cada `%d` e `%s`
no lugar: a montagem confere isso, e o texto que faltar aparece em inglês. Pull requests com idiomas
novos são bem-vindos.

## Problemas comuns

- **Sem som:** falta o `dspfirm.cdc` (veja acima).
- **O jogo não acha o disco:** o `.cue` e o `.bin` precisam estar em `/3ds/hmbtn/`, e o nome do `.bin`
  deve ser o que está escrito dentro do `.cue`.
- **Travou:** ao abrir de novo, pode haver um `/3ds/hmbtn/freeze.log`. Ele ajuda a achar a causa.

## Aviso legal

Projeto de fãs, sem ligação com Natsume, Marvelous, Victor Interactive, Sony ou Nintendo. As marcas e o
jogo são dos seus donos. É preciso ter a sua própria cópia.

**Não compartilhe o que você montar.** O `hmbtn.3dsx` e o `hmbtn.cia` contêm o código do jogo traduzido, e o
`texto-pt.dat` e a imagem do disco contêm dados do jogo. Compartilhe só o endereço deste repositório.

## Créditos

- Port para 3DS: [Nerqs](https://github.com/Nerqs).
- Desempenho: [higorhgon](https://github.com/higorhgon), autor do renderizador e das otimizações que tornaram
  possível a câmera a 60 quadros (desde a 8.17).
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
