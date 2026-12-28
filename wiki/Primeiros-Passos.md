# Primeiros Passos

[🇺🇸 English](Getting-Started) · 🇧🇷 Português · [🇪🇸 Español](Primeros-Pasos)

O ROSilicon instala o Ragnarok Online LATAM no seu Mac e roda o jogo. Você não
precisa de Windows, de Boot Camp nem de saber nada sobre o Wine — o aplicativo
já carrega tudo, menos o cliente do jogo, que ele baixa para você.

<p align="center">
  <img src="https://raw.githubusercontent.com/wiki/victormlourenco/ROSilicon/images/launcher-pt-BR.png" width="620" alt="A janela do ROSilicon, pronta para jogar">
</p>

## Antes de começar

- Um Mac com **Apple Silicon** — M1, M2, M3, M4 ou mais recente. Macs com Intel
  não são compatíveis. (Menu Apple › **Sobre Este Mac**: a linha do chip precisa
  dizer *Apple*.)
- **macOS 27** ou mais recente. O Rosetta 2 não é necessário.
- Cerca de **12 GB livres** no disco. Só o cliente do jogo tem uns 4,8 GB para
  baixar.

## 1. Baixe

Acesse a [página de versões](https://github.com/victormlourenco/ROSilicon/releases/latest)
e baixe o **ROSilicon-&lt;versão&gt;.dmg**.

## 2. Instale o aplicativo

Abra a imagem de disco baixada e arraste o **ROSilicon** para a pasta
**Aplicativos** que aparece ao lado. Depois ejete a imagem de disco.

## 3. Abra pela primeira vez

O macOS avisa que o aplicativo foi baixado da internet e pergunta se você quer
abri-lo. Clique em **Abrir**. Isso é feito uma única vez.

## 4. Instale o jogo

Clique em **Instalar**. O aplicativo percorre uma lista curta e mostra em que
ponto está:

| | |
|---|---|
| **Runtime do Wine** | Já vem dentro do aplicativo. Nada para baixar. |
| **Prefixo do Wine** | O ambiente Windows em que o jogo roda, criado para você. |
| **Cliente do jogo** | Cerca de 4,8 GB, baixados do servidor oficial, verificados e extraídos. Se uma versão anterior já instalou o jogo, ele é copiado de lá. |

O download é a parte demorada. Se ele for interrompido — você fecha o
aplicativo, o Wi-Fi cai — clique em **Instalar** de novo e ele continua de onde
parou. O botão **Registro**, embaixo da janela, mostra tudo em detalhe.

## 5. Jogue

Clique em **Jogar**. O jogo abre, e daqui em diante essa é a rotina inteira:
abrir o ROSilicon e clicar em **Jogar**.

- Clique em **Jogar** de novo com o jogo aberto para abrir um **segundo
  cliente** na mesma instalação — útil para um personagem vendendo.
- **Encerrar jogo** fecha todos os clientes de uma vez.
- **Reparar** confere a instalação e refaz o que estiver faltando.

## Ajustes que valem a pena

Eles ficam no **menu `…`**, no canto superior direito da janela, e cada escolha
é lembrada.

- **Usar ⌘ nos atalhos do jogo** — ligado por padrão. Manda ⌘A/C/V/X/Z para o
  jogo como os atalhos de Alt que o cliente espera, em vez dos comandos de
  edição do Mac. Use Control para copiar e colar no chat.
- **Usar F1–F12 como teclas de função no jogo** — **desligado por padrão, e a
  maioria das pessoas quer ligar.** Sem isso, F1–F12 mudam o brilho e o volume
  em vez de acionar as barras de atalho. Ligado, a fileira de cima manda F1–F12
  enquanto houver um cliente aberto, e volta ao normal assim que você fecha o
  jogo. Segure `fn` para brilho e volume nesse meio-tempo.
- **Mostrar a atividade do jogo no Discord** — ligado por padrão. Seus amigos
  veem você **jogando Ragnarok Online**, e há quanto tempo.

## Se algo der errado

| Problema | O que fazer |
|---|---|
| O download trava ou falha | Clique em **Instalar** de novo. Ele continua e confere o que já baixou. |
| F1–F12 mudam o brilho durante o jogo | Ligue **Usar F1–F12 como teclas de função no jogo** no menu `…`. |
| O jogo trava ou não abre | Mande o registro para nós, como abaixo. |

Continua travado? Segure **⌥ Option** no menu `…`, escolha **Copiar registro** e
[abra uma issue](https://github.com/victormlourenco/ROSilicon/issues) com ele
colado. É o registro que torna um problema resolvível.

## Para remover

**Limpar pasta de instalação…**, no menu `…`, move para o Lixo tudo o que o
aplicativo instalou, depois de perguntar. Em seguida arraste o ROSilicon de
Aplicativos para o Lixo. Não fica nada em outro lugar do seu Mac.

---

Atualizar é só trocar o ROSilicon em Aplicativos por uma versão mais nova — o
jogo, os perfis e os ajustes continuam onde estão.
