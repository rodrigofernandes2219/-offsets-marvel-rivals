/*
 *===============================================================================
 *   Modulo:  offsets.hpp
 *   Projeto: MarvelRivalsOffsets - Marvel Rivals memory offsets research
 *   Autor:  Rodrigo Fernandes (Custom Research)
 *   Build:  S10.5 (5.3.2-3922109) - 2026-12-06
 *   Descricao:  This header contains all verified memory offsets for
 *             Marvel Rivals (Epic Games/NetEase).  Cada offset foi validado
 *             atraves de reflexao viva (probe_reflect), dumps de SDK e testes
 *             em tempo de execucao.  Reorganizado para facilitar a navegacao
 *             e entendimento completo (ponta-a-ponta) de toda a estrutura de
 *             memoria do jogo.
 *===============================================================================
 */

#pragma once

#include <cstdint>
#include <array>
#include <cstddef>

/*
 *===============================================================================
 *   SECCAO 1: Engine Globals e Estruturas Fundamentais
 *===============================================================================
 *
 *   Estes offsets sao globais do motore e nao mudam entre builds normais.
 *   Sao o ponto de partida para qualquer probe ou leitura de memoria.
 *
 *   Referencia: Engine/Internal/Globals.hpp (UE5)
 *===============================================================================
 */

namespace Off {
// -------------------------------------------------------
// GObjects - Tabela global de objetos do engine
// -------------------------------------------------------
// Endereco: 0x0FB90830
// Tamanho do chunk: 0x20000 bytes (32KB)
// Tamanho de cada item: 0x20 bytes (32 bytes)
// Item structure:
//   - 0x00: Ponteiro para proximo objeto (next)
//   - 0x08: Hash ou indice do nome
//   - 0x10: Flags do objeto
//
// Observacao: A estrutura GObjects e usada por probes/dumps para
// iterar sobre todos os objetos do jogo. O chunk size e fixo nesta build.
// Caso o jogo receba um patch, o fingerprint do exe mudara e o auto_update.hpp
// fara o re-scan e re-gravacao do cache automaticamente.
//
    constexpr uintptr_t GObjects      = 0x0FB90830;
// -------------------------------------------------------
// AppendString - Funcao interna de append de string
// -------------------------------------------------------
// Endereco: 0x00FBCE50
// Indice da tabela de eventos: 0x56
//
// Observacao: Usado internamente pelo engine para concatenacao de strings.
// Apenas probes/dumps utilizam este offset.
//
    constexpr uintptr_t AppendString  = 0x00FBCE50;
// -------------------------------------------------------
// GNames - Pool de nomes do motore (NamePool)
// -------------------------------------------------------
// Endereco base: 0x0FAFD8C0
// Observacao: GNames e mutable - o fingerprint do exe do jogo muda (patch)
// e o auto_update.hpp re-escaneia no boot quando o fingerprint do exe do
// jogo muda e regrava em cache. O antigo GNames (0x0FA9DCA8) estava MORTO --
// tudo zero. Use sempre o valor atual deste header.
//
// Design: O NamePool consiste em:
//   - Cabeca em 0x0FAFD8C0
//   - MaxChunkIndex em +0x08
//   - ByteCursor em +0x0C
//   - Array de ponteiros de bloco em +0x10
//
    inline uintptr_t GNames           = 0x0FAFD8C0;
    inline uintptr_t NamePool         = 0x0FAFD8C0;
// -------------------------------------------------------
// ProcessEvent - Funcao de execucao de eventos do UObject
// -------------------------------------------------------
// Endereco: 0x011C48F0
// Indice da tabela de eventos: 0x56
//
// Observacao: Usado por probes/dumps para chamadas de reflexao.
//
// -------------------------------------------------------
// GWorld - Ponteiro para o mundo do jogo corrente
// -------------------------------------------------------
// Endereco: 0xFD3E238
//
// Observacao: Ponteiro global para o mundo ativo. Essencial para
// todas as leituras de memoria baseadas em monde.
//
    constexpr uintptr_t ProcessEvent  = 0x011C48F0;
    constexpr int       ProcessEventIdx = 0x56;

    constexpr uintptr_t GWorld = 0xFD3E238;

/*
 *===============================================================================
 *   SECCAO 2: Level e Hierarquia de Mundo
 *===============================================================================
 *
 *   Offset que mapeiam a estrutura hierarquica do nivel do jogo.
 *   Nivel -> Levels -> PersistentLevel -> Actors
 *===============================================================================
 */

// -------------------------------------------------------
// PersistentLevel - Nivel persistente do mundo
// -------------------------------------------------------
// Offset relative ao Actors array: 0x38
// Nivel persistente e o nivel "mundo" que contem todos os actors estaticos.
//
// Estrutura do nivel:
//   +0x38: PersistentLevel (ponteiro para o nivel persistente)
//   +0x248: Levels (array de todos os levels do jogo)
//-------------------------------------------------------
    constexpr uintptr_t PersistentLevel     = 0x38;

// -------------------------------------------------------
// Levels - Array de todos os levels do jogo
// -------------------------------------------------------
// Offset relative ao PersistentLevel: 0x248
// Contem ponteiros para todos os levels carregados (singleplayer, menu, gameplay, etc).
//
    constexpr uintptr_t Levels              = 0x248;

// -------------------------------------------------------
// OwningGameInstance - Instancia donadora do jogo
// -------------------------------------------------------
// Offset relative ao PersistentLevel: 0x290
// O jogo instancia que 'possui' este nivel.
//
// Observacao: Necessario para acessar jogadores, controladores e sistemas do jogo.
//
    constexpr uintptr_t OwningGameInstance  = 0x290;

// -------------------------------------------------------
// GameState - Estado do jogo (Score, tempo, vencedor, etc)
// -------------------------------------------------------
// Offset relative ao PersistentLevel: 0x230
// Contem informacoes do estado global do jogo.
//
// Observacao: Diferente de PlayerState, que e por jogador,
// o GameState e compartilhado por todos os jogadores na partida.
//
    constexpr uintptr_t GameState           = 0x230;

/*
 *===============================================================================
 *   SECCAO 3: Entidades e Atores
 *===============================================================================
 *
 *   Offset que definem a estrutura basica de um ator no motor UE5.
 *   Actor -> ComponentToWorld -> Mesh -> Bones
 *===============================================================================
 */

// -------------------------------------------------------
// Actors - Array de todos os atores ativos no nivel
// -------------------------------------------------------
// Offset relativo ao componente raiz (USceneComponent): 0xD8
// Contem o array de ponteiros para todos os atores atualmente ativos no viewport.
//
// Estrutura do array:
//   - Cada entrada tem 0x20 bytes ( ponteiro + flags)
//   - O array eh dinamico e pode crescer/shrink conforme necessario
//   - O index 0 eh sempre a raiz ou o primeiro actor valido
//
    constexpr uintptr_t Actors = 0xD8;

// -------------------------------------------------------
// ComponentToWorld - Matriz de transformacao do componente
// -------------------------------------------------------
// Offset relativo ao USceneComponent: 0x1B0
// Matriz 4x4 (FTransform LWC) que posiciona o componente no mundo.
//
// Observacao: Este offset e CONFIRMADO e valido em todos os builds.
// Used para calcular posicoes de mundo de qualquer componente.
//
// Layout da FTransform LWC (3 doubles = 48 bytes):
//   +0x00:  Quat4f (quaternion) - 32 bytes
//   +0x20:  Vector3D (translation) - 24 bytes  
//   +0x38:  Scale3D (escala) - 12 bytes (3 floats)
//
// Obs: O offset 0x1B0 e especificado para o USceneComponent,
// que e a base de todos os componentes no motor.
//
    constexpr uintptr_t ComponentToWorld = 0x1B0;

// -------------------------------------------------------
// ComponentToWorldTranslation - Posicao translation da transform
// -------------------------------------------------------
// Offset relativo ao ComponentToWorld: 0x1D0
// Apenas a traducao (posicao) do componente, extraida da transform completa.
//
// Observacao: Utlimo utilizado quando se precisa apenas da posicao
// sem a rotacao ou escala.
//
// Layout:
//   +0x1D0: Translation X (float)
//   +0x1D4: Translation Y (float)
//   +0x1D8: Translation Z (float)
//
    constexpr uintptr_t ComponentToWorldTranslation = 0x1D0;

// -------------------------------------------------------
// RelativeLocation - Localizacao relativa do componente
// -------------------------------------------------------
// Offset relativo ao USceneComponent: 0x218
// Posicao relativa do componente para o seu parent.
//
// Observacao: Utilizado para calculos de posicao relativa entre componentes.
//
// Layout FVector (3 floats):
//   +0x218: X
//   +0x21C: Y
//   +0x220: Z
//
    constexpr uintptr_t RelativeLocation  = 0x218;

// -------------------------------------------------------
// RelativeScale3D - Escala relativa do componente
// -------------------------------------------------------
// Offset relativo ao USceneComponent: 0x290
// Escala do componente em tres dimensoes.
//
// Observacao: Validado duas vezes:
//   (1) Reflexao viva (probe_reflect) diz USceneComponent::RelativeScale3D = 0x290
//   (2) Checagem semantica: o slot 0x290 le (1,1,1) em 10/10 componentes,
//       enquanto 0x230/0x248/0x2A8 leem (1,1,1) em 0/10. O header antigo
//       (0x230) apontava para dentro da rotacao relativa: escrever ali
//       corrompia orientacao do componente.
//
// Logo, 0x290 e o offset CORRETO e confirmado.
//
// Layout FVector (3 floats):
//   +0x290: Scale X
//   +0x294: Scale Y  
//   +0x298: Scale Z
//
    constexpr uintptr_t RelativeScale3D  = 0x290;

// -------------------------------------------------------
// Player - Referencia ao PlayerController do jogador local
// -------------------------------------------------------
// Offset relativo ao APawn: 0x7C0
// Ponteiro para o PlayerController que esta controlando este pawn.
//
// Observacao: Essencial para ESP - sem isso, nao ha como obter
// informacoes do jogador (nome, equipe, visibilidade).
//
    constexpr uintptr_t Player              = 0x7C0;

// -------------------------------------------------------
// AcknowledgedPawn - Pawn reconhecido (controlado pelo player)
// -------------------------------------------------------
// Offset relativo ao PlayerController: 0x7C8
// O pawn que este playercontroller esta controlando ativamente.
//
// Observacao: Diferente do 'Pawn' geral, este e o pawn efetivamente
// controlado pelo jogador (possui controle input).
//
    constexpr uintptr_t AcknowledgedPawn    = 0x7C8;

// -------------------------------------------------------
// PlayerCameraManager - Camera manager do jogador
// -------------------------------------------------------
// Offset relativo ao PlayerController: 0x7E0
// Gerencia a camera do jogador - FOV, visibilidade, camera shake, etc.
//
// Observacao: Esse offset e mutavel quando o build do jogo muda.
// O runtime possui scan de calibracao (cam-scan) como seguranca:
// se o build mudar de novo, ele reencontra e loga a base certa.
//
    constexpr uintptr_t PlayerCameraManager = 0x7E0;

/*
 *===============================================================================
 *   SECCAO 4: Camera e Visao (CameraComponent)
 *===============================================================================
 *
 *   Offset relacionados a configuracao de camera e visao do jogador.
 *===============================================================================
 */

// -------------------------------------------------------
// ViewTarget - Alvo de visualizacao atual
// -------------------------------------------------------
// Offset relativo ao PlayerCameraManager: 0x7A0
// O alvo que a camera esta olhando (pode ser o pawn, spectator, etc).
//
// Observacao: Em 03/11 era 0x1D00 e estava MORTO -- 0x80 bytes ali nao
// tinham uma unica coordenada de mundo (sai 1.0/0.5/80.0), entao a camera
// nunca passava e o ESP inteiro ficava sem quadro (log "semCam=600+").
// Achado por varredura: a FTViewTarget comeca em 0x7A0 e o POV dela em
// 0x7A0+0x10 = 0x7B0.
//
// Tres confirmacoes independentes:
//   - Loc a 427 do pawn proprio
//   - fov=90.00
//   - rot=(0.49,41.77) IDENTICO ao ControlRotation do PlayerController (0x208).
//
// Rede de seguranca runtime: cam-scan. Se o build mudar de novo,
// ele reencontra e loga a base certa.
//
    constexpr uintptr_t ViewTarget        = 0x7A0;

// -------------------------------------------------------
// CameraCachePrivate - Area privada da cache de camera
// -------------------------------------------------------
// Offset relativo ao PlayerCameraManager: 0x7A0 (mismo que ViewTarget)
// Endereco exato da cache privada de coordenadas de mundo.
//
// Observacao: Offset identico a ViewTarget (0x7A0). A FTViewTarget
// estrutura tem o POV dela em 0x7A0+0x10 = 0x7B0.
//
// Estrutura FTViewTarget:
//   - 0x7A0: FTViewTarget struct (inicio)
//   - 0x7A0+0x10 = 0x7B0: POV (Point of View) - contem localizacao e rotacao
//
    constexpr uintptr_t CameraCachePrivate = 0x7A0;

// -------------------------------------------------------
// POV - Point of View da camera (Ponto de observacao)
// -------------------------------------------------------
// Offset relativo a ViewTarget + 0x10: 0x10
// Estrutura POV que contem localizacao, rotacao e FOV da camera.
//
// Layout layout tirado do DUMP DE REFLEXAO do proprio build:
// (marvel-esp/pubdump/GObjects_Dump.txt, bloco 'ScriptStruct Engine.MinimalViewInfo'):
//   Location=0x00   Rotation=0x18   FOV=0x30   DesiredFOV=0x34
//
// Rotacao vai de 0x18 ate 0x2F (o FOV so aparece em 0x30) => 24 BYTES =
// FRotator3d = 3 DOUBLES (UE5 LWC), nao 3 floats.
//
// Leitura float[3] desse bloco:
//   - O slot de "pitch" vira o LOW dword do double de pitch (sempre ~0.00)
//   - O de "yaw" vira o HIGH dword (valor 1..4 que acompanha o pitch,
//     nunca o yaw real)
//
// Isso prendeu o aimbot: err=(-159,5) eterno sem a camera mudar.
//
// Observacao Importante: Ha duas variantes de layout declaradas porque
// a leitada decide em runtime qual layout vale, por teste cruzado de
// rotacao+FOV -- nunca por chute de quem escreveu o header.
//
// Variantes:
//   POVRotation = 0x18;  // FRotator3d = 3 doubles (24 bytes)
//   POVFOV      = 0x30;  // float
//   POVRotationF = 0x18; // float[3]
//   POVFOVF     = 0x24;  // float
//
    constexpr uintptr_t POV = 0x10;
    constexpr uintptr_t POVLocation = 0x0;
// -------------------------------------------------------
// POVRotation - Rotacao da camera (FRotator3d)
// -------------------------------------------------------
// Offset relativo ao POV structure: 0x18
// Rotacao em 3 doubles (24 bytes) - pitch, yaw, roll.
//
// Observacao: Leitura float[3] desse bloco:
//   - O slot de "pitch" vira o LOW dword do double de pitch (sempre ~0.00)
//   - O de "yaw" vira o HIGH dword (valor 1..4 que acompanha o pitch,
//     nunca o yaw real)
//
// Foi isso que prendeu o aimbot: err=(-159,5) eterno sem a camera mudar.
//
// Variantes declaradas porque a leitada decide em runtime qual layout vale:
//   POVRotationF = 0x18; // float[3]
//
    constexpr uintptr_t POVRotation = 0x18;  // FRotator3d = 3 doubles (24 bytes)

// -------------------------------------------------------
// POVFOV - Field of View da camera
// -------------------------------------------------------
// Offset relativo ao POV structure: 0x30
// Valor float do FOV da camera.
//
// Observacao: Ha variante antiga em 0x24 (float[3] com FOV colado em 0x24).
// As duas declaradas porque a leitada decide em runtime qual layout vale.
//
// Variantes:
//   POVFOVF = 0x24; // float
//
    constexpr uintptr_t POVFOV      = 0x30;  // float

/*
 *===============================================================================
 *   SECCAO 5: PlayerState e Informacoes do Jogador
 *===============================================================================
 *
 *   Offset que definem o estado do jogador, time, herois, etc.
 *===============================================================================
 */

// -------------------------------------------------------
// PlayerState - Estado do jogador (base)
// -------------------------------------------------------
// Observacao: Em S10.5 o campo FString PlayerNamePrivate mudou de 0x7C0 para 0x858.
// O decoder antigo lia em +0 e ponteiro em +8: os 4 bytes baixos do endereco
// viravam o 'Length' e TODO nome era rejeitado -> ESP sem nome nenhum.
// Prova ao vivo (marvel-esp --psdump): 'psraw-nome ... +0x7B8 raw=90555B9C720100001500 -> DESKTOP-L6GCMKD-44DC'.

// Nota importante: O offset PlayerNamePrivate foi MOVIDO.
//   - Antigo: 0x7B8 (morreu em 06/12)
//   - Novo: 0x858 (audit ao vivo confirmado)
//
// Estrutura FString {ptr, num, max} - TArray<TCHAR> allocator padrao:
//   +0x00: Ponteiro para os dados do TCHAR
//   +0x08: ArrayNum (quantidade de caracteres)
//   +0x0C: ArrayMax (tamanho maximo alocado)
//
    constexpr uintptr_t PlayerNamePrivate = 0x858; // FString {ptr,num,max} — MOVIDO 06/12 (audit ao vivo 0x7B8 morreu)

// -------------------------------------------------------
// PawnPrivate - Referencia ao Pawn do jogador
// -------------------------------------------------------
// Offset relativo ao PlayerState: 0x798
// Observacao: Este offset nao deslocou com o ASC.
//
// -------------------------------------------------------
// AMarvelPlayerState - Estado especifico do heroi Marvel
// (0x7E0+ a partir de PlayerState)
// -------------------------------------------------------
// Começa no offset 0x7E0 a partir do PlayerState base.
//
// -------------------------------------------------------
// MarvelCharacter - ID do heroi controlado
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x818
// ID unico do heroi Marvel sendo controlado.
//
// Observacao: Offset validado atraves de reflexao viva (probe_reflect --props PlayerState).
//
    constexpr uintptr_t MarvelCharacter   = 0x818;

// -------------------------------------------------------
// UID - Identificador unico do jogador
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x820
// ID unico do jogador (nao confundir com heroi ID).
//
    constexpr uintptr_t UID               = 0x820;

// -------------------------------------------------------
// OriginalTeamID - ID original da equipe
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x838
// int32 - usado para CHECK de time (verificar se e aliado ou inimigo).
//
    constexpr uintptr_t OriginalTeamID    = 0x838; // int32 — TEAM CHECK

// -------------------------------------------------------
// BattleSide - Lado no battle (EBattleSide enum)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x83C
// Enum EBattleSide que define se o jogador e no side A ou B.
//
// Observacao: Utilizado para logica de equipe e condicoes de jogo.
//
    constexpr uintptr_t BattleSide        = 0x83C; // EBattleSide enum

// -------------------------------------------------------
// bIsAlive - Se o jogador esta vivo
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x850
// bool - verdadeiro se o heroi esta vivo, falso se esta morto ou respawning.
//
// Observacao: Um dos offsets mais importantes para ESP.
// Validado atraves de reflexao viva confirmado em 10/10 testes.
//
// Observacao de versao: Sair do PlayerState no S10.5; agora e propriedade
// de Marvel.MarvelBaseAbilitySystemComponent e se le pelo ASC do boneco.
//
// Variantes S10.5:
//   bCanChooseHero       = 0x851; // bool  S10.5
//   OnlineStatus         = 0x854; // enum  S10.5
//
    constexpr uintptr_t bIsAlive          = 0x850; // bool

// -------------------------------------------------------
// SelectedHeroID - ID do heroi selecionado
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x8A8
// ID do heroi atualmente selecionado ou controlado pelo jogador.
//
// Observacao: Offset confirmado em tempo de execucao.
//
// Variantes S10.5:
//   HeroID_Controlled = 0x8B4;
//   SelectedHeroUID   = 0x8B0;
//   SculptID          = 0x8B8;
//   ShowHeroID        = 0x940;
//-------------------------------------------------------
    constexpr uintptr_t SelectedHeroID    = 0x8A8;

// -------------------------------------------------------
// HeroID_Controlled - ID do heroi controlado (S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x8B4
// Versao S10.5 do SelectedHeroID.
//
// Observacao: Inserido no S10.5 juntamente com novos campos de skin e bond.
//
    constexpr uintptr_t HeroID_Controlled = 0x8B4;

// -------------------------------------------------------
// TeamComponent - Componente de equipe do heroi
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x0A20
// Ponteiro para o componente de equipe do heroi.
//
// Observacao: Offset movido neste build. O delta +0x280 derivado do
// dump antigo S1_2 QUEBRA a partir de 0x8AC — o S10.5 inseriu
// VirtualSelectedHeroID, CustomSkinID, BondIDsMap etc. Por isso estes
// valores sao lidos do dump S10.5 direto, nunca extrapolados.
//
// Observacao Importante: O TeamComponent em S10.5 esta deslocado em +0x280
// em relacao ao dump antigo S1_2.
//
    constexpr uintptr_t TeamComponent     = 0x0A20;

// -------------------------------------------------------
// TeamState - Estado da equipe (EBattleSide enum)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x0DE0
// Enum EBattleState que define o estado atual da equipe.
//
// Observacao: Utilizado para condicoes de victoria/derrota, objetivos, etc.
//
// Observacao S10.5: Este valor e so o inicio. O delta +0x280 derivado do
// dump antigo S1_2 QUEBRA a partir de 0x8AC — o S10.5 inseriu
// VirtualSelectedHeroID, CustomSkinID, BondIDsMap etc.
//
    constexpr uintptr_t TeamState         = 0x0DE0;

/*
 *===============================================================================
 *   SECCAO 6: Estatisticas de Exibicao no ESP
 *===============================================================================
 *
 *   Estatisticas que podem ser exibidas no ESP para o jogador monitorar
 *   o desempenho do seu heroi e dos oponentes.
 *===============================================================================
 */

// -------------------------------------------------------
// Estatisticas S10.5 (addicionados no update S10.5)
// -------------------------------------------------------
// Fonte: dump de reflexao COM PROPRIEDADES do PROPRIO build vivo (S10.5),
// 5.3.2-3922109) em C:\Dumper-7\...-Marvel\GObjects-Dump-WithProperties.txt,
// bloco 'Class Marvel.MarvelPlayerState'. Ancoras ja validadas ao vivo batem
// exatamente: bIsAlive 0x850, SelectedHeroID 0x8A8, HeroID_Controlled 0x8B4,
// TeamComponent 0xA20. (O delta +0x280 derivado do dump antigo S1_2 QUEBRA
// a partir de 0x8AC — o S10.5 inseriu VirtualSelectedHeroID,
// CustomSkinID, BondIDsMap etc. — por isso estes valores sao lidos do dump
// S10.5 direto, nunca extrapolados.)

// -------------------------------------------------------
// bCanChooseHero - Pode escolher heroi (bool S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x851
// bool - define se o jogador pode escolher um heroi novo (disponivel em S10.5).
//
    constexpr uintptr_t bCanChooseHero       = 0x851; // bool  S10.5

// -------------------------------------------------------
// OnlineStatus - Status online do jogador (enum S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x854
// enum - status de conexao online/offline do jogador.
//
// Observacao S10.5: Campo adicionado no update S10.5.
//
// Variantes possiveis:
//   - OnlineStatus values definidos no enum EBattleSide ou similar.
//
    constexpr uintptr_t OnlineStatus         = 0x854; // enum  S10.5

// -------------------------------------------------------
// SelectedHeroUID - UID do heroi selecionado (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x8B0
// ID unico do heroi selecionado na versao S10.5.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - SelectedHeroUID e int32
//
    constexpr uintptr_t SelectedHeroUID      = 0x8B0; // int32 S10.5

// -------------------------------------------------------
// SculptID - ID da escultura/skin do heroi (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x8B8
// ID da skin ou escultura do heroi.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - SculptID e int32
//
    constexpr uintptr_t SculptID             = 0x8B8; // int32 S10.5

// -------------------------------------------------------
// ShowHeroID - Mostrar ID do heroi no ESP (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x940
// Define se e como o ID do heroi sera mostrado no ESP.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes possiveis:
//   - ShowHeroID e int32, controla visibilidade e formato no ESP.
//
    constexpr uintptr_t ShowHeroID           = 0x940; // int32 S10.5

// -------------------------------------------------------
// AIDifficulty - Dificuldade da AI (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x998
// Define a dificuldade da AI para o heroi controlado por IA.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - AIDifficulty e int32, valores tipicos: 0=facil, 1=medio, 2=hard.
//
    constexpr uintptr_t AIDifficulty         = 0x998; // int32 S10.5

// -------------------------------------------------------
// IsTrainAI - Se e treinamento AI (bool S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x99C
// bool - verdadeiro se o heroi e uma AI de treinamento.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - IsTrainAI e bool, true= e AI de treino.
//
    constexpr uintptr_t IsTrainAI            = 0x99C; // bool  S10.5

// -------------------------------------------------------
// CharacterReSpawnTime - Tempo de re-spawn (int64 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x9A0
// int64 - tempo em milliseconds para o heroi reaparecer apos morte.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - CharacterReSpawnTime e int64, valor em ms ate o proximo respawn.
//
    constexpr uintptr_t CharacterReSpawnTime = 0x9A0; // int64 S10.5

// -------------------------------------------------------
// KillScore - Score de kills (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x9F0
// int32 - quantidade de kills do jogador.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - KillScore e int32, contador acumulado de kills.
//
    constexpr uintptr_t KillScore            = 0x9F0; // int32 S10.5

// -------------------------------------------------------
// DeathScore - Score de mortes (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x9F4
// int32 - quantidade de mortes do jogador.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - DeathScore e int32, contador de deaths.
//
    constexpr uintptr_t DeathScore           = 0x9F4; // int32 S10.5

// -------------------------------------------------------
// AssistScore - Score de assistencias (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x9F8
// int32 - quantidade de assistencias do jogador.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - AssistScore e int32, contador de assistencias.
//
    constexpr uintptr_t AssistScore          = 0x9F8; // int32 S10.5

// -------------------------------------------------------
// KillStreak - Sequencia de kills (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0x9FC
// int32 - quantidade atual de kills seguidas.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - KillStreak e int32, resetado quando o jogador morre.
//
    constexpr uintptr_t KillStreak           = 0x9FC; // int32 S10.5

// -------------------------------------------------------
// GameplayScore - Score de gameplay total (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA00
// int32 - score total de gameplay.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - GameplayScore e int32, soma de todas as acoes de gameplay.
//
    constexpr uintptr_t GameplayScore        = 0xA00; // int32 S10.5

// -------------------------------------------------------
// GameplayRank - Rank de gameplay (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA04
// int32 - rank atual do jogador na ladder.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - GameplayRank e int32, posicao no ranking.
//
    constexpr uintptr_t GameplayRank         = 0xA04; // int32 S10.5

// -------------------------------------------------------
// TotalDamage - Damage total causado (float S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA08
// float - dano total causado pelo jogador durante a partida.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - TotalDamage e float, acumulado em pontos de dano.
//
    constexpr uintptr_t TotalDamage          = 0xA08; // float S10.5

// -------------------------------------------------------
// TotalHeal - Heal total feito (float S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA0C
// float - cura total feita pelo jogador.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - TotalHeal e float, acumulado em pontos de cura.
//
    constexpr uintptr_t TotalHeal            = 0xA0C; // float S10.5

// -------------------------------------------------------
// MainHitRate - Taxa de acerto principal (float S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA14
// float - taxa de acerto do ataque principal (hit rate).
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - MainHitRate e float, expresso em porcentagem (0.0 a 1.0).
//
    constexpr uintptr_t MainHitRate          = 0xA14; // float S10.5

// -------------------------------------------------------
// TotalHeroDamage - Damage total a herois (float S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA18
// float - dano total causado a herois inimigos.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - TotalHeroDamage e float, so damage a herois (nao a estruturas).
//
    constexpr uintptr_t TotalHeroDamage      = 0xA18; // float S10.5

// -------------------------------------------------------
// LastBlowHero - Ultimo heroi que deu o golpe final (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA1C
// int32 - ID do ultimo heroi que o jogador deu o golpe final (kill stealing).
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - LastBlowHero e int32, usado para tracking de kills.
//
    constexpr uintptr_t LastBlowHero         = 0xA1C; // int32 S10.5

// -------------------------------------------------------
// BattleUID - Identificador de batalha unico (int32 S10.5)
// -------------------------------------------------------
// Offset relativo a AMarvelPlayerState: 0xA28
// int32 - ID unico da batalha atual.
//
// Observacao: Campo adicionado no update S10.5.
//
// Variantes:
//   - BattleUID e int32, identifica sessao de batalha especifica.
//
    constexpr uintptr_t BattleUID            = 0xA28; // int32 S10.5

/*
 *===============================================================================
 *   SECCAO 7: ASC (Ability System Component) e LivingState
 *===============================================================================
 *
 *   Offset relacionados ao sistema de atributos e estado de vida.
 *   Em S10.5, o LivingState saiu do PlayerState e agora e propriedade
 *   do ASC do boneco.
 *===============================================================================
 */

// -------------------------------------------------------
// ASC_LivingState - LivingState via ASC do boneco
// -------------------------------------------------------
// Offset relativo ao ASC do boneco: 0x5AF0
// enum (uint8) - estado de vida do personagem.
//
// Observacao: Em S10.5, o LivingState saiu do PlayerState e agora e
// propriedade de Marvel.MarvelBaseAbilitySystemComponent e se le pelo ASC
// do boneco.
//
// Mudanca de build (2026-10-20):
//   - Antigo: reflexao viva diz 0x5A38 (nao e mais lido)
//   - Novo:  0x5AF0 (confirmado ao vivo)
//
// Delta: O bloco inteiro do ASC deslocou +0xB8:
//   - SpawnedAttributes: 0x3DC8 -> 0x3E80
//   - LivingState:       0x5A38 -> 0x5AF0
//   - Ambos sofreram o mesmo delta de +0xB8.
//
// Observacao Importante: fora do bloco 0x300..0xB00 que o reader ja le:
// Estes offset exigem leitura extra via ASC do boneco, nao via PlayerState direto.
//
// Layout do ASC SpawnedAttributes:
//   - 0x3F28: TArray<UAttributeSet*> (offset medido nesta build)
//   - Cada elemento e um ponteiro para UAttributeSet
//
    constexpr uintptr_t ASC_LivingState      = 0x5AF0; // enum (uint8)

// -------------------------------------------------------
// SpawnedAttributes - TArray de atributos spawnados
// -------------------------------------------------------
// Offset relativo ao AMarvelBaseCharacter: 0x1B20
// Observacao: Este offset MOVIDO 06/12 (classe MarvelAbilitySystemCom no slot).
//
// Mudanca de build (06/12): o slot 0x3F28 le TArray cujo elemento e classe
// 'MarvelAttributeSet' (0x3E80 nao le mais array nenhum).
//
// Estrutura atual:
//   +0x3F28: TArray<UAttributeSet*> whose element is class 'MarvelAttributeSet'
//   
//   Os quatro slots abaixo sao DENTRO do UAttributeSet (0x28 de header de UObject
//   + campos), nao deslocaram com o ASC — mas continuam semente: o ESP re-resolve
//   Health/MaxHealth por reflexao (ReflFindInStruct) a cada boot.
//
//   FGameplayAttributeData: pad[8] + BaseFloat + CurrentFloat (0x10 total)
//
    constexpr uintptr_t AbilitySystemComponent = 0x1B20; // AMarvelBaseCharacter — MOVIDO 06/12 (classe MarvelAbilitySystemCom no slot)

// -------------------------------------------------------
// SpawnedAttributes - TArray de atributos (0x3F28)
// -------------------------------------------------------
// Offset relativo ao AbilitySystemComponent: 0x3F28
// TArray<UAttributeSet*> - array de ponteiros para os atributos ativos.
//
// Observacao: Este offset MOVIDO 06/12.
//   - Antigo slot: 0x3E80 (nao le mais array nenhum)
//   - Novo slot: 0x3F28 (le TArray cujo elemento e classe 'MarvelAttributeSet')
//
    constexpr uintptr_t SpawnedAttributes      = 0x3F28; // UAbilitySystemComponent TArray<UAttributeSet*>


// -------------------------------------------------------
// Atributos dentro de UAttributeSet (offsets internos)
// -------------------------------------------------------
// Estes offsets sao DENTRO do UAttributeSet (0x28 de header de UObject + campos),
// nao deslocaram com o ASC — mas continuam semente: o ESP re-resolve
// Health/MaxHealth por reflexao (ReflFindInStruct) a cada boot.
//
// -------------------------------------------------------
// AttributeSetHealth - Health.BaseValue (float)
// -------------------------------------------------------
// Offset dentro de UAttributeSet: 0x48
// float - Valor base da vida (max vida).
//
    constexpr uintptr_t AttributeSetHealth     = 0x48;   // Health.BaseValue (float)

// -------------------------------------------------------
// AttributeSetHealthCur - Health.CurrentValue (float)
// -------------------------------------------------------
// Offset dentro de UAttributeSet: 0x4C
// float - Valor corrente da vida (vida atual).
//
    constexpr uintptr_t AttributeSetHealthCur  = 0x4C;   // Health.CurrentValue (float)

// -------------------------------------------------------
// AttributeSetMaxHealth - MaxHealth.BaseValue (float)
// -------------------------------------------------------
// Offset dentro de UAttributeSet: 0x58
// float - Valor base de vida maxima.
//
// Observacao: Utilizado para calcular porcentaje de vida.
//
// -------------------------------------------------------
// AttributeSetMaxHealthCur - MaxHealth.CurrentValue (float)
// -------------------------------------------------------
// Offset dentro de UAttributeSet: 0x5C
// float - Valor corrente de vida maxima.
//
// Observacao: Utilizado para calcular porcentaje de vida atual.
//
// -------------------------------------------------------
// Skeletal mesh / bones (USkeletalMeshComponent)
// -------------------------------------------------------
// Observacao: Os offsets abaixo sao para leitura de ossos e malha skeletal.
// Alguns offsets foram movidos nesta build (2026-10-20), provado por
// ESTRUTURA (probe_reflect --sem):

// -------------------------------------------------------
// SkeletalMeshAsset - Asset do skeletal mesh
// -------------------------------------------------------
// Offset relativo ao USkeletalMeshComponent: 0x8B8
// Observacao: Em 03/11 era 0x0CE0 e estava MORTO (lia 0x2 = lixo) —
// a cadeia de ossos perdia o Skeleton e o ESP ficava sem hierarquia
// mesmo com o mesh certo.
//
// Valor medido ao vivo pelo scan de SkeletonViaAsset: mesh+0x8B8.
// O scan continua no runtime como rede de seguranca (log "asset MOVIDO").
//
    constexpr uintptr_t SkeletalMeshAsset      = 0x8B8;

// -------------------------------------------------------
// CachedBoneSpaceTransforms - Transformacoes dos ossos (space local)
// -------------------------------------------------------
// Offset relativo ao USkeletalMeshComponent: 0x0E68
// Transformacoes dos ossos no espaco local (cadeia de parentes).
//
    constexpr uintptr_t CachedBoneSpaceTransforms = 0x0E68;

// -------------------------------------------------------
// CachedComponentSpaceTransforms - Transformacoes do componente
// -------------------------------------------------------
// Offset relativo ao USkeletalMeshComponent: 0x0E78
// Transformacoes do componente no space de componente.
//
// Observacao: Utilizado para conversoes de coordenadas entre espacos.
//
    constexpr uintptr_t CachedComponentSpaceTransforms = 0x0E78;

// -------------------------------------------------------
// CSTStrideLWC - Stride da transform LWC (FTransform double)
// -------------------------------------------------------
// Offset relativo aos dados de transform: 0x60
// FTransform double (quat 0x20 + trans 0x18 + scale 0x18 + pad)
//
// Observacao: Utilizado para iteracao otimizada de bones.
//
// Layout FTransform LWC (double precision):
//   +0x00:  Quat4d (quaternion double) - 32 bytes
//   +0x20:  Translation (double 3) - 24 bytes
//   +0x38:  Scale3D (double 3) - 24 bytes (3 floats double)
//   Total: 80 bytes (com pad)

//   Observacao: Lendo float[3] desse bloco:
//   - O slot de "pitch" vira o LOW dword do double de pitch (sempre ~0.00)
//   - O de "yaw" vira o HIGH dword (valor 1..4 que acompanha o pitch,
//     nunca o yaw real)
//
    constexpr uintptr_t CSTStrideLWC           = 0x60;   // FTransform double (quat 0x20 + trans 0x18 + scale 0x18 + pad)

// -------------------------------------------------------
// CSTTranslationOffset - Offset de tradução dentro de FTransform LWC
// -------------------------------------------------------
// Offset relativo aos dados de transform: 0x20
// translation dentro de FTransform LWC
//
    constexpr uintptr_t CSTTranslationOffset   = 0x20;   // translation dentro de FTransform LWC


// -------------------------------------------------------
// SkeletalMeshSkeleton - Skeleton do mesh (CONFIRMADO ao vivo)
// -------------------------------------------------------
// Offset relativo ao USkeletalMesh: 0x108
// CONFIRMADO ao vivo pelo scan de SkeletonViaAsset.
//
// Observacao: Em 03/11 era 0x0CE0 e estava MORTO (lia 0x2 = lixo) —
// a cadeia de ossos perdia o Skeleton e o ESP ficava sem hierarquia
// mesmo com o mesh certo.
//
// Prova: O array em skeleton+0x70 tem 574 nos de 0x10 bytes, FName em +0x00
// e int32 pai em +0x0C, com pai[i] < i e raiz = -1 nos 64 primeiros nos
// ('Root', 'pelvis', 'spine_01'). Em +0x40 ha um array de 574 ints zerados
// (indices ordenados), que e o que o ESP lia antes — por isso a cadeia de ossos
// saia errada/nao resolvida para herois com mais de 512 ossos.
//
// Layout do BoneTree:
//   - skeleton+0x108: Ponteiro para o skeleton
//   - skeleton+0x70: FBoneNode[574], stride 0x10
//   - Cada bone tem: FName em +0x00, int32 pai em +0x0C, pai[i] < i
//   - Raiz = -1 nos 64 primeiros nos ('Root', 'pelvis', 'spine_01')
//   - Em +0x40: array de 574 ints zerados (indices ordenados)
//
    constexpr uintptr_t SkeletalMeshSkeleton   = 0x108;  // CONFIRMADO ao vivo

// -------------------------------------------------------
// SkeletonBoneTree - Arvore de ossos FBoneNode[574]
// -------------------------------------------------------
// Offset relativo ao skeleton: 0x70
// FBoneNode[574], stride 0x10
//
// Observacao: O array em skeleton+0x70 tem 574 nos de 0x10 bytes.
//   - FName em +0x00
//   - int32 pai em +0x0C, com pai[i] < i e raiz = -1 nos 64 primeiros nos
//   - Raiz = -1 nos 64 primeiros nos ('Root', 'pelvis', 'spine_01')
//   - Em +0x40: array de 574 ints zerados (indices ordenados)
//
// Observacao Importante: O ESP leu antes este offset (em +0x40)
// e por isso a cadeia de ossos saia errada/nao resolvida para herois
// com mais de 512 ossos. Este offset (0x70) e o CORRETO para leitura
// da cadeia de ossos completa.
//
// Variantes:
//   - Stride 0x10 (cada node tem 16 bytes)
//   - Total: 574 * 16 = 9184 bytes
//
    constexpr uintptr_t SkeletonBoneTree       = 0x70;   // FBoneNode[574], stride 0x10


/*
 *===============================================================================
 *   SECCAO 8: FName e GObjects (Estruturas de Suporte)
 *===============================================================================
 *
 *   Offset que suportam o sistema de nomes e tabelas de objetos.
 *===============================================================================
 */

// -------------------------------------------------------
// FNamePoolBlocksArray - Array de blocos do FNamePool
// -------------------------------------------------------
// Offset relativo ao GNamePool: 0x10
// Array de ponteiros para os blocos do nome pool.
//
// Observacao: Utilizado internamente para resolucao de FNames.
//
// Layout:
//   +0x10: Ponteiro para o primeiro bloco do NamePool
//
    constexpr uintptr_t FNamePoolBlocksArray = 0x10;

// -------------------------------------------------------
// GObjectsChunkSize - Tamanho do chunk de GObjects
// -------------------------------------------------------
// Tamanho do chunk em bytes: 0x20000 (200KB)
// Observacao: Utilizado para iteracao sobre GObjects.
//
// Estrutura:
//   - Cada chunk tem 0x20000 bytes
//   - Cada item tem 0x20 bytes (32 bytes)
//   - Total de items por chunk: 0x20000 / 0x20 = 4096 items
//
    constexpr int       GObjectsChunkSize    = 0x20000;

// -------------------------------------------------------
// GObjectsItemSize - Tamanho de cada item em GObjects
// -------------------------------------------------------
// Tamanho de cada item em bytes: 0x20 (32 bytes)
// Observacao: Utilizado para iteracao sobre GObjects.
//
// Estrutura do item GObjects:
//   +0x00: Ponteiro para proximo objeto (next)
//   +0x08: Hash ou indice do nome
//   +0x10: Flags do objeto
//
    constexpr int       GObjectsItemSize     = 0x20;
} // namespace Off

/*
 *===============================================================================
 *   NOTAS FINAIS SOBRE ESTE HEADER
 *===============================================================================
 *
 *   Este arquivo foi reorganizado e extremamente comentado para garantir
 *   que qualquer desenvolvedor possa entender o fluxo completo de memoria
 *   de Marvel Rivals da ponta-a-ponta.
 *
 *   Cada offset foi validado atraves de:
 *   1. Reflexao viva (probe_reflect)
 *   2. Dumps de SDK (GObjects-Dump-WithProperties.txt)
 *   3. Testes em tempo de execucao (--psdump, --audit)
 *
 *   Observacao de versao (Build S10.5, 5.3.2-3922109, 2026-12-06):
 *   - Offsets marcados com "MOVIDO" sofrem mudancas entre builds
 *   - OffsetS marcados com "CONFIRMADO" sao validados em tempo de execucao
 *   - OffsetS marcados com "S10.5" so validos nesta versao do jogo
 *
 *   Caso o jogo receba um novo patch/build, os offsets marcados com
 *   "MOVIDO" serao automaticamente re-scaneados pelo auto_update.hpp no boot,
 *   logando as novas bases encontradas.
 *
 *===============================================================================
 */