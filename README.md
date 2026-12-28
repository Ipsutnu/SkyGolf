# SkyGolf 0.1.21

Minigame de golfe de 2 a 18 buracos para Skyrim Special Edition e Anniversary Edition. Cada buraco vale um ponto e vence a partida quem somar mais pontos.

## Instalação

Instale o ZIP do mod no seu gerenciador e habilite `SkyGolfAssets.esp`. Use a versão de SKSE64 e Address Library correspondente ao seu Skyrim, além do SKSE Menu Framework. Os dois jogadores online precisam também do PlayerHub e do SkyBridge 1.0.0. Instale o SkyGolf em ambos. A inicialização bloqueia Skyrim VR.

Os modos locais funcionam em interiores e exteriores. O modo online usa exteriores. O padrão é de três buracos. O SkyGolf cria o INI na primeira execução e lê a configuração existente nas próximas. Abra `SkyGolf → Play`.

| Modo | Como funciona |
| --- | --- |
| Local | P1 e P2 alternam na mesma máquina. |
| Call Someone | Chama um NPC disponível num raio de 2.000 unidades. O NPC joga com a lógica da CPU. |
| Vs. CPU | Você e a CPU alternam. A CPU procura um tee e buraco válidos, e usa o mesmo simulador para escolher a tacada. Se a busca falhar, você pode marcar os pontos. A máquina usa o personagem local para representar as duas tacadas. |
| 1P/2P | O host escolhe Rounds no menu Play e coloca o tee com os tacos cruzados. O convidado se aproxima, aponta para o tee e usa Activate. Ambos confirmam um valor igual de ouro. Confirme zero para jogar sem aposta. |

## Controles

| Situação | Controle |
| --- | --- |
| Colocação | Mouse para olhar, W/S para avançar ou recuar na direção da mira, A/D para deslocar de lado, Espaço para subir e C para descer. Segure Shift para acelerar o voo. Use o scroll para ajustar o multiplicador, que comeca em 2,4x. Activate confirma primeiro o tee, depois o buraco. O círculo verde marca um ponto válido. |
| Mira | Mova o mouse na horizontal e na vertical para mirar. Mirar para cima eleva a tacada e reduz sua velocidade. O scroll ajusta o zoom. F alterna entre a camera da bola e a vista aerea fixa, com mira horizontal. Q alterna entre iron e putter. Espaco desiste do buraco atual. |
| Tacada | Segure o botão esquerdo ou Activate para oscilar a barra. Solte para travar a força e iniciar o swing. |
| Voo e cinematica | Um rastro branco curto acompanha a bola durante o voo e a rolagem. A camera segue a bola e permanece no ponto de parada por cinco segundos. O mouse horizontal orbita a camera no ponto de parada. Activate pula localmente. No online, os dois jogadores confirmam para pular antes. |
| Aposta | Mova o cursor com o mouse. Os botões ajustam a proposta em 10, 100 ou 1.000 de ouro. OK ou Enter confirma. |
| Saída | F10 ou Leave match no menu. |

Os acabamentos de taco, bandeira e bola ficam abaixo de Leave Match e são salvos localmente no INI. O buraco é uma peça visual sobre o terreno, com captura física simulada.

A bola, o buraco e a bandeira usam os modelos NIF na cena 3D do Skyrim. A bola de cada jogador começa no mesmo tee. Os jogadores alternam a colocação dos buracos e a ordem de saída. Uma bola que sai da área volta à posição anterior com uma penalidade de uma tacada. Uma falha da simulação repete a tacada sem penalidade. O limite é de oito tacadas contabilizadas por jogador a cada buraco. Os dois veem a bandeira emissiva. Quando ela estiver distante ou obstruída, o feixe e o marcador ajudam a localizar o buraco.

Durante a mira, os jogadores ficam a cerca de 200 unidades da bola quando o terreno permite. Se ambos desistirem do buraco, o ponto vai para quem tiver menos tacadas. Uma contagem igual deixa o buraco empatado. Se apenas um desistir, o outro tem ate dez tentativas adicionais para acertar o buraco e ganhar o ponto. Se esgotar as tentativas sem acertar, o buraco termina sem ponto.

O buraco e a bola podem ficar até 4.096 unidades do tee. O alcance do SkyBridge vale para a comunicação entre os jogadores. No online, a colocação também precisa caber nas coordenadas relativas ao ponto de início transmitidas pelo protocolo. Pontos de colocação precisam de suporte seco e espaço para o jogador ficar em pé.

## Online

No online, a versao 0.1.21 usa o mesmo protocolo da 0.1.15 e da 0.1.16. O personagem usa as animações padrão do Skyrim. O SkyGolf anima o taco separadamente, a partir da posição da bola. O SkyBridge troca a mira, a força, o lançamento confirmado, o resultado da colisão decidido pelo host, o turno, a posição da bola e as mensagens de aposta. A reprodução visual local pode divergir brevemente se os dois clientes têm colisões diferentes para o cenário. O resultado do host corrige a posição final.

Uma interrupção breve pausa a partida e a mesma sessão pode retomar quando o parceiro reaparece. Se a sessão expira, o ouro ainda reservado é devolvido. Empates devolvem as apostas e desistência confirmada dá a vitória ao outro jogador. Carregar uma partida salva encerra a rodada em memória. Se aquele save foi feito com ouro reservado, o co-save permite devolver a reserva e limpar os objetos temporários.

Ative `SkyGolf → Debug → Debug Logs` para mais detalhes. A opção fica no INI e o arquivo `SkyGolf.log` é recriado a cada execução do Skyrim.

## Build and verification

SkyGolf 0.1.21 is a native Windows x64 SKSE plugin (C++23).
Install Visual Studio 2022 with Desktop Development with C++, CMake 3.21+, Git and vcpkg separately. No dependency code or binaries are checked into this repository.

From the repository root in PowerShell:

```powershell
git clone https://github.com/alandtse/CommonLibSSE-NG.git extern/CommonLibSSE-NG
git -C extern/CommonLibSSE-NG checkout 9955ae3b18dd0aedbebb58fa207a4b7180eb6d67
git -C extern/CommonLibSSE-NG submodule update --init --recursive
# VCPKG_ROOT is the local vcpkg checkout directory (set by the developer).
& "$env:VCPKG_ROOT/vcpkg.exe" install spdlog directxtk rapidcsv --triplet x64-windows-static-md
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DSKYGOLF_BUILD_CHECKS=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix package
```

The known local vcpkg checkout was `dc31f86a441067d6c2e9e4ad52988eb41ef4f442`. CommonLibSSE-NG tracks the pinned OpenVR submodule. Its source configuration fetches MinHook v1.3.4 for the HDE64 decoder. To use an existing checkout, set `COMMONLIB_SOURCE_DIR`. You may additionally set `COMMONLIB_RELEASE_LIBRARY` to a matching externally compiled x64 Release library (all SE/AE/VR layouts, same CommonLib headers/dependency ABI); this alternative avoids rebuilding CommonLib.

### Generate the original game assets

The source generator creates the original NIF meshes, tiny DDS textures and `SkyGolfAssets.esp`. Install the Windows x64 PyNifly add-on (25.10.0 used for local verification) with its matching NiflyDLL from [PyNifly releases](https://github.com/BadDogSkyrim/PyNifly/releases), then use the add-on root as the import path:

```powershell
$env:PYTHONPATH = "<PyNifly installation>/io_scene_nifly"
python tools/make_assets.py package
```

Install generated `package` in a mod manager. The build/test/asset output directories are intentionally ignored; no game-owned assets are needed to generate models. Do not ship original Skyrim binaries or files.

`SkyGolfChecks` tests simulated physics and transport. It does not launch Skyrim. In-game controls, model appearance, network sync and runtime hook compatibility require a live game test.

## License

SkyGolf source uses the GNU General Public License v3; see `LICENSE`. The dependency notices and exact license texts are in `SkyGolf-Licenses/`. The upstream CommonLibSSE-NG GPL linking/modding exceptions are preserved.
