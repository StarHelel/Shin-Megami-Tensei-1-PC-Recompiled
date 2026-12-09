# Kongo no Xbox One X (Dev Mode) — instalação de teste

Pacote: `port/Kongo/build-uwp/msix/Kongo.SMT1_<versão>_x64.msix` (gerado por
`port/Kongo/uwp/make_msix.ps1` a partir de `build-uwp/AppX`, que vem do `stage_uwp.py`),
assinado com o certificado de teste `CN=Kongo` (`Kongo.cer` ao lado).

**Pacote leve** (`make_msix.ps1 -Lite` → `Kongo.SMT1_<versão>_x64_lite.msix`, ~130 MB): sem as
FMVs HD e as texturas HD (o jogo mostra as originais). Use este no console: a área de instalação
do Dev Mode é pequena e separada do armazenamento normal; o pacote completo (4,85 GB) falhou com
`0x80070070` ("espaço insuficiente no disco") num One X com 800 GB livres.

## 1. Console em Dev Mode
1. No Xbox, instale o app **Xbox Dev Mode** da loja e faça a ativação (conta de
   desenvolvedor da Microsoft Partner Center).
2. O console reinicia no Dev Mode e abre o **Dev Home**.
3. No Dev Home, ligue o **Device Portal** (Remote Access Settings → "Enable Xbox Device
   Portal", com usuário e senha). O endereço aparece na tela, por exemplo
   `https://192.168.x.x:11443`.

## 2. Instalar
1. No PC, abra o endereço do Device Portal no navegador (aceite o aviso do certificado do
   próprio console) e entre com o usuário e a senha.
2. **Home → Add** → escolha o `.msix` → Next.
3. Se pedir dependência, adicione `Microsoft.VCLibs.x64.14.00.appx` (a versão de loja,
   não a "Desktop"). Normalmente o console já tem.
4. Start. O pacote tem ~5 GB; a cópia pela rede leva alguns minutos.

## 3. Marcar como jogo (importante)
No Dev Home, selecione **Shin Megami Tensei 1** → View details → **App type: Game**.
Como "App" o console limita memória e GPU; como "Game" o app tem até 5 GB e a GPU inteira.

## 4. Logs e saves
Pasta do app no console: Device Portal → **File explorer** → `LocalAppData` →
`Kongo.SMT1_240e4zkhq38cm` → `LocalState`.

- `kongo.log` (erros do jogo), `kongo.out.log` (mensagens gerais), `uwp.log` (camada UWP).
  São gravados sem buffer: sobrevivem a um fechamento forçado.
- `saves\card1.mcd`, `saves\card2.mcd` e `saves\openbios\*.pst`: para levar o save do PC,
  envie os arquivos de `port/Kongo/saves` para essa pasta pelo mesmo File explorer
  (com o jogo fechado).

## 5. No PC (opcional)
Instalar o `.msix` num PC pede o certificado confiável: importe `Kongo.cer` em
**Máquina local → Pessoas Confiáveis** e dê dois cliques no `.msix`. Para desenvolvimento,
o pacote solto (`Add-AppxPackage -Register build-uwp\AppX\AppxManifest.xml`) continua mais
rápido.
