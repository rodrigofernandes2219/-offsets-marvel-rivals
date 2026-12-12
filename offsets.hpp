#pragma once
#include <cstdint>

namespace Off {
    // GObjects/AppendString/ProcessEvent: usados so por probes/dumps.
    constexpr uintptr_t GObjects      = 0x0FB90830;
    constexpr uintptr_t AppendString  = 0x00FBCE50;
    // FNamePool medido nesta build: cabeca em 0x0FAFD8C0, MaxChunkIndex em +0x08,
    // ByteCursor em +0x0C e o array de ponteiros de bloco em +0x10.
    // (Off::GNames antigo = 0x0FA9DCA8 estava MORTO — tudo zero.)
    // GNames/NamePool e GWorld sao MUTAVEIS: o auto_update.hpp re-escaneia no
    // boot quando o fingerprint do exe do jogo muda (patch) e regrava em cache.
    inline uintptr_t GNames           = 0x0FAFD8C0;
    inline uintptr_t NamePool         = 0x0FAFD8C0;
    constexpr uintptr_t ProcessEvent  = 0x011C48F0;
    constexpr int       ProcessEventIdx = 0x56;

    inline uintptr_t GWorld = 0xFD3E238;

    constexpr uintptr_t PersistentLevel     = 0x38;
    constexpr uintptr_t Levels              = 0x248;
    constexpr uintptr_t OwningGameInstance  = 0x290;
    constexpr uintptr_t GameState           = 0x230;

    constexpr uintptr_t Actors = 0xD8;

    constexpr uintptr_t Owner        = 0x430;
    constexpr uintptr_t RootComponent = 0x500;

    constexpr uintptr_t PlayerState = 0x728;

    constexpr uintptr_t Mesh = 0x798;

    // USceneComponent — CONFIRMADO
    constexpr uintptr_t ComponentToWorld = 0x1B0;
    constexpr uintptr_t ComponentToWorldTranslation = 0x1D0;
    constexpr uintptr_t RelativeLocation  = 0x218;
    // RelativeScale3D (FVector LWC = 3 doubles) — MEDIDO duas vezes nesta build:
    // (1) reflexao viva (probe_reflect --audit) diz USceneComponent::RelativeScale3D
    //     = 0x290; (2) checagem semantica: o slot 0x290 le (1,1,1) em 10/10
    //     componentes, enquanto 0x230/0x248/0x2A8 leem (1,1,1) em 0/10. O header
    //     antigo (0x230) apontava para dentro da rotacao relativa: escrever escala
    //     ali corrompia orientacao do componente.
    constexpr uintptr_t RelativeScale3D  = 0x290;

    // APlayerController
    constexpr uintptr_t Player              = 0x7C0;
    constexpr uintptr_t AcknowledgedPawn    = 0x7C8;
    constexpr uintptr_t PlayerCameraManager = 0x7E0;

    // APlayerCameraManager
    constexpr uintptr_t ViewTarget        = 0x7A0;
    // 03/11: era 0x1D00 e estava MORTO — 0x80 bytes ali nao tem uma unica
    // coordenada de mundo (sai 1.0/0.5/80.0), entao a camera nunca passava e o
    // ESP inteiro ficava sem quadro (log "semCam=600+"). Achado por varredura:
    // a FTViewTarget comeca em 0x7A0 e o POV dela em 0x7A0+0x10 = 0x7B0. Tres
    // confirmacoes independentes: loc a 427 do pawn proprio, fov=90.00 e
    // rot=(0.49,41.77) IDENTICO ao ControlRotation do PlayerController (0x208).
    // O runtime ainda tem a varredura de calibracao (cam-scan) como rede de
    // seguranca: se o build mudar de novo, ele reencontra e loga a base certa.
    constexpr uintptr_t CameraCachePrivate = 0x7A0;

    constexpr uintptr_t POV = 0x10;
    constexpr uintptr_t POVLocation = 0x0;
    // Layout tirado do DUMP DE REFLEXAO do proprio build
    // (marvel-esp/pubdump/GObjects_Dump.txt, bloco 'ScriptStruct Engine.MinimalViewInfo'):
    //   Location=0x00   Rotation=0x18   FOV=0x30   DesiredFOV=0x34
    // Rotation vai de 0x18 ate 0x2F (o FOV so aparece em 0x30) => 24 BYTES =
    // FRotator3d = 3 DOUBLES (UE5 LWC), nao 3 floats. Lendo float[3] desse bloco
    // o slot de "pitch" vira o LOW dword do double de pitch (sempre ~0.00) e o de
    // "yaw" vira o HIGH dword (valor 1..4 que acompanha o pitch, nunca o yaw real)
    // — foi isso que prendeu o aimbot: err=(-159,5) eterno sem a camera mudar.
    constexpr uintptr_t POVRotation = 0x18;  // FRotator3d = 3 doubles (24 bytes)
    constexpr uintptr_t POVFOV      = 0x30;  // float
    // Variante do build antigo (float[3] com FOV colado em 0x24). Os dois ficam
    // declarados porque a leitada decide em runtime qual layout vale, por teste
    // cruzado de rotacao+FOV — nunca por chute de quem escreveu o header.
    constexpr uintptr_t POVRotationF = 0x18; // float[3]
    constexpr uintptr_t POVFOVF      = 0x24; // float

    // APlayerState (base)
    // MOVIDO nesta build: a REFLEXAO VIVA (probe_reflect --props PlayerState) diz
    // 0x7B8 com tamanho 0x10, nao 0x7C0. O campo e um FString = TArray<TCHAR> com
    // o allocator padrao, entao a ordem MEDIDA e ponteiro(+0x00), ArrayNum(+0x08),
    // ArrayMax(+0x0C). O decoder antigo lia num em +0 e ponteiro em +8: os 4 bytes
    // baixos do endereco viravam o 'Length' e TODO nome era rejeitado -> ESP sem
    // nome nenhum com o offset certo. Prova ao vivo (marvel-esp --psdump):
    // 'psraw-nome ... +0x7B8 raw=90555B9C720100001500 -> DESKTOP-L6GCMKD-44DC'.
    // Continua re-confirmado em runtime por ReflFind; este valor e so a semente.
    constexpr uintptr_t PlayerNamePrivate = 0x858; // FString {ptr,num,max} — MOVIDO 06/12 (audit ao vivo 0x7B8 morreu)
    constexpr uintptr_t PawnPrivate       = 0x798;

    // AMarvelPlayerState (0x7E0+)
    constexpr uintptr_t MarvelCharacter   = 0x818;
    constexpr uintptr_t UID               = 0x820;
    constexpr uintptr_t OriginalTeamID    = 0x838; // int32 — TEAM CHECK
    constexpr uintptr_t BattleSide        = 0x83C; // EBattleSide enum
    constexpr uintptr_t bIsAlive          = 0x850; // bool
    constexpr uintptr_t SelectedHeroID    = 0x8A8;
    constexpr uintptr_t HeroID_Controlled = 0x8B4;
    constexpr uintptr_t TeamComponent     = 0x0A20;
    constexpr uintptr_t TeamState         = 0x0DE0;

    // ---- stats do AMarvelPlayerState (exibicao no ESP) ----
    // Fonte: dump de reflexao COM PROPRIEDADES do PROPRIO build vivo (S10.5,
    // 5.3.2-3922109) em C:\Dumper-7\...-Marvel\GObjects-Dump-WithProperties.txt,
    // bloco 'Class Marvel.MarvelPlayerState'. Ancoras ja validadas ao vivo batem
    // exatamente: bIsAlive 0x850, SelectedHeroID 0x8A8, HeroID_Controlled 0x8B4,
    // TeamComponent 0xA20. (O delta +0x280 derivado do dump antigo S1_2 da
    // pubdump QUEBRA a partir de 0x8AC — o S10.5 inseriu VirtualSelectedHeroID,
    // CustomSkinID, BondIDsMap etc. — por isso estes valores sao lidos do dump
    // S10.5 direto, nunca extrapolados.)
    constexpr uintptr_t bCanChooseHero       = 0x851; // bool  S10.5
    constexpr uintptr_t OnlineStatus         = 0x854; // enum  S10.5
    constexpr uintptr_t SelectedHeroUID      = 0x8B0; // int32 S10.5
    constexpr uintptr_t SculptID             = 0x8B8; // int32 S10.5
    constexpr uintptr_t ShowHeroID           = 0x940; // int32 S10.5
    constexpr uintptr_t AIDifficulty         = 0x998; // int32 S10.5
    constexpr uintptr_t IsTrainAI            = 0x99C; // bool  S10.5
    constexpr uintptr_t CharacterReSpawnTime = 0x9A0; // int64 S10.5
    constexpr uintptr_t KillScore            = 0x9F0; // int32 S10.5
    constexpr uintptr_t DeathScore           = 0x9F4; // int32 S10.5
    constexpr uintptr_t AssistScore          = 0x9F8; // int32 S10.5
    constexpr uintptr_t KillStreak           = 0x9FC; // int32 S10.5
    constexpr uintptr_t GameplayScore        = 0xA00; // int32 S10.5
    constexpr uintptr_t GameplayRank         = 0xA04; // int32 S10.5
    constexpr uintptr_t TotalDamage          = 0xA08; // float S10.5
    constexpr uintptr_t TotalHeal            = 0xA0C; // float S10.5
    constexpr uintptr_t MainHitRate          = 0xA14; // float S10.5
    constexpr uintptr_t TotalHeroDamage      = 0xA18; // float S10.5
    constexpr uintptr_t LastBlowHero         = 0xA1C; // int32 S10.5
    constexpr uintptr_t BattleUID            = 0xA28; // int32 S10.5
    // LivingState saiu do PlayerState no S10.5; agora e propriedade de
    // Marvel.MarvelBaseAbilitySystemComponent e se le pelo ASC do boneco.
    // MOVIDO nesta build (2026-10-20): reflexao viva diz 0x5AF0 (0x5A38 nao e
    // mais lido). O bloco inteiro do ASC deslocou +0xB8: SpawnedAttributes
    // 0x3DC8 -> 0x3E80 e LivingState 0x5A38 -> 0x5AF0, o mesmo delta nos dois.
    constexpr uintptr_t ASC_LivingState      = 0x5AF0; // enum (uint8)
    // fora do bloco 0x300..0xB00 que o reader ja le: exigem leitura extra
    constexpr uintptr_t MarvelGameState      = 0xE60; // ptr  S10.5
    constexpr uintptr_t MarvelGameMode       = 0xE68; // ptr  S10.5
    constexpr uintptr_t bAllowBeSpectated    = 0xF18; // bool S10.5

    // UGameInstance / ULocalPlayer / UPlayer
    constexpr uintptr_t LocalPlayers    = 0x40;
    constexpr uintptr_t PlayerController = 0x38;

    // Marvel attributes (UMarvelBaseAttributeSet via ASC SpawnedAttributes)
    // FGameplayAttributeData: pad[8] + BaseFloat + CurrentFloat (0x10 total)
    constexpr uintptr_t AbilitySystemComponent = 0x1B20; // AMarvelBaseCharacter — MOVIDO 06/12 (classe MarvelAbilitySystemCom no slot)
    // MOVIDO nesta build (06/12): o slot 0x3F28 le TArray cujo elemento e classe
    // 'MarvelAttributeSet' (0x3E80 nao le mais array nenhum).
    constexpr uintptr_t SpawnedAttributes      = 0x3F28; // UAbilitySystemComponent TArray<UAttributeSet*>
    // Os quatro slots abaixo sao DENTRO do UAttributeSet (0x28 de header de UObject
    // + campos), nao deslocaram com o ASC — mas continuam semente: o ESP re-resolve
    // Health/MaxHealth por reflexao (ReflFindInStruct) a cada boot.
    constexpr uintptr_t AttributeSetHealth     = 0x48;   // Health.BaseValue (float)
    constexpr uintptr_t AttributeSetHealthCur  = 0x4C;   // Health.CurrentValue (float)
    constexpr uintptr_t AttributeSetMaxHealth  = 0x58;   // MaxHealth.BaseValue (float)
    constexpr uintptr_t AttributeSetMaxHealthCur = 0x5C; // MaxHealth.CurrentValue (float)

    // Skeletal mesh / bones (USkeletalMeshComponent)
    // 03/11: era 0x0CE0 e estava MORTO (lia 0x2 = lixo) — a cadeia de ossos
    // perdia o Skeleton e o ESP ficava sem hierarquia mesmo com o mesh certo.
    // Valor medido ao vivo pelo scan de SkeletonViaAsset: mesh+0x8B8.
    // O scan continua no runtime como rede de seguranca (log "asset MOVIDO").
    constexpr uintptr_t SkeletalMeshAsset      = 0x8B8;
    constexpr uintptr_t CachedBoneSpaceTransforms = 0x0E68;
    constexpr uintptr_t CachedComponentSpaceTransforms = 0x0E78;
    constexpr uintptr_t CSTStrideLWC           = 0x60;   // FTransform double (quat 0x20 + trans 0x18 + scale 0x18 + pad)
    constexpr uintptr_t CSTTranslationOffset   = 0x20;   // translation dentro de FTransform LWC
    // USkeletalMesh: Skeleton em +0x108; USkeleton: BoneTree TArray em +0x40
    // MOVIDO nesta build (2026-10-20), provado por ESTRUTURA (probe_reflect --sem):
    // o array em skeleton+0x70 tem 574 nos de 0x10 bytes, FName em +0x00 e int32
    // pai em +0x0C, com pai[i] < i e raiz = -1 nos 64 primeiros nos ('Root',
    // 'pelvis', 'spine_01'). Em +0x40 ha um array de 574 ints zerados (indices
    // ordenados), que e o que o ESP lia antes — por isso a cadeia de ossos saia
    // errada/nao resolvida para herois com mais de 512 ossos.
    constexpr uintptr_t SkeletalMeshSkeleton   = 0x108;  // CONFIRMADO ao vivo
    constexpr uintptr_t SkeletonBoneTree       = 0x70;   // FBoneNode[574], stride 0x10

    // FName / GObjects
    constexpr uintptr_t FNamePoolBlocksArray = 0x10;
    constexpr int       GObjectsChunkSize    = 0x20000;
    constexpr int       GObjectsItemSize     = 0x20;
}
