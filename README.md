# Marvel Rivals Offsets

Pesquisa de offsets de memoria do Marvel Rivals (Epic Games / NetEase).

> Aviso: Este repositorio contem offsets de memoria pesquisados para fins de estudo e pesquisa de engenharia reversiva. O uso para modificar o cliente do jogo ou obter vantagem indevida em partidas online pode violar os Termos de Servico do jogo e resultar em banimento. Use por sua propria conta e risco.

## Informacoes do Projeto

| Campo | Valor |
|-------|-------|
| Modulo | offsets.hpp |
| Projeto | MarvelRivalsOffsets - Marvel Rivals memory offsets research |
| Autor | Rodrigo Fernandes (Custom Research) |
| Build alvo | S10.5 (5.3.2-3922109) |
| Data | 2026-12-06 |

## Como os offsets foram validados

Cada offset contido em offsets.hpp foi verificado por, no minimo, um dos seguintes metodos:

1. Reflexao viva (probe_reflect) — lecao direta de propriedades e estruturas do engine em tempo de execucao.
2. Dumps de SDK — analise de GObjects-Dump-WithProperties.txt e blocos de classes (ex: Class Marvel.MarvelPlayerState).
3. Testes de tempo de execucao — comandos --psdump, --audit e scans de calibracao (cam-scan).

## Marcacao de offset

No offsets.hpp, alguns offsets carregam anotacoes curtas ao lado da declaracao. O significado de cada uma:

| Marcador | Significado |
|----------|-------------|
| MOVIDO | O offset mudou entre builds e e re-scaneado automaticamente pelo auto_update.hpp no boot quando o fingerprint do exe muda. |
| S10.5 | Valido apenas nesta versao do jogo (build S10.5). |
| bool / int32 / int64 / float / enum | Tipo de dado esperado na leitura de memoria. Util para interpretar o valor bruto lido. |

## Descricao detalhada dos offsets

Abaixo, a documentacao completa do que cada offset faz, onde fica, como foi validado e notas historicas de build.

---

### Sessao 1 — Engine Globals e Estruturas Fundamentais

Offsets globais do motor. Nao mudam entre builds normais e sao o ponto de partida para qualquer probe ou leitura de memoria.

Referencia: Engine/Internal/Globals.hpp (UE5).

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| GObjects | 0x0FB90830 | uintptr_t | Tabela global de objetos do engine. Endereco base. Chunk de 0x20000 bytes (32KB), cada item de 0x20 bytes (32 bytes). Estrutura do item: +0x00 ponteiro prox, +0x08 hash/indice nome, +0x10 flags. Usado por probes/dumps para iterar todos os objetos do jogo. |
| AppendString | 0x00FBCE50 | uintptr_t | Funcao interna de concatenacao de strings do engine. Indice da tabela de eventos: 0x56. Usado apenas por probes/dumps. |
| GNames | 0x0FAFD8C0 | uintptr_t (mutable) | Pool de nomes do motore (NamePool). Endereco base. Mutable: o fingerprint do exe muda com patch e o auto_update.hpp re-escaneia no boot. O valor antigo 0x0FA9DCA8 estava MORTO (tudo zero). Use sempre o valor atual deste header. Design: cabeca em 0x0FAFD8C0, MaxChunkIndex em +0x08, ByteCursor em +0x0C, array de ponteiros de bloco em +0x10. |
| NamePool | 0x0FAFD8C0 | uintptr_t | Alias de GNames. |
| ProcessEvent | 0x011C48F0 | uintptr_t | Funcao de execucao de eventos do UObject. Indice da tabela de eventos: 0x56. Usado por probes/dumps para chamadas de reflexao. |
| ProcessEventIdx | 0x56 | int | Indice da tabela de eventos associado a ProcessEvent. |
| GWorld | 0xFD3E238 | uintptr_t | Ponteiro global para o mundo do jogo corrente. Essencial para todas as leituras de memoria baseadas em mundo. |

---

### Sessao 2 — Level e Hierarquia de Mundo

Offsets que mapeiam a estrutura hierarquica do nivel: Nivel -> Levels -> PersistentLevel -> Actors.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| PersistentLevel | 0x38 | uintptr_t | Offset relativo ao array de Actors. Nivel persistente (mundo) que contem todos os actores estaticos. Estrutura: +0x38 PersistentLevel, +0x248 Levels. |
| Levels | 0x248 | uintptr_t | Offset relativo ao PersistentLevel. Array de ponteiros para todos os levels carregados (singleplayer, menu, gameplay, etc). |
| OwningGameInstance | 0x290 | uintptr_t | Offset relativo ao PersistentLevel. Instancia do jogo que possui este nivel. Necessario para acessar jogadores, controladores e sistemas do jogo. |
| GameState | 0x230 | uintptr_t | Offset relativo ao PersistentLevel. Estado global do jogo (score, tempo, vencedor). Diferente de PlayerState (por jogador), e compartilhado por todos. |

---

### Sessao 3 — Entidades e Atores

Offsets que definem a estrutura basica de um ator UE5: Actor -> ComponentToWorld -> Mesh -> Bones.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| Actors | 0xD8 | uintptr_t | Offset relativo ao componente raiz (USceneComponent). Array de ponteiros para todos os atores ativos no viewport. Cada entrada 0x20 bytes; array dinamico; index 0 raiz/primeiro ator valido. |
| ComponentToWorld | 0x1B0 | uintptr_t | Offset relativo ao USceneComponent. Matriz 4x4 (FTransform LWC) que posiciona o componente no mundo. Confirmado e valido em todos os builds. Layout LWC (3 doubles = 48 bytes): +0x00 Quat4f, +0x20 Vector3D translacao, +0x38 Scale3D. |
| ComponentToWorldTranslation | 0x1D0 | uintptr_t | Offset relativo ao ComponentToWorld. Apenas a traducao (posicao) do componente, extraida da transform completa. Layout: +0x1D0 X, +0x1D4 Y, +0x1D8 Z (floats). |
| RelativeLocation | 0x218 | uintptr_t | Offset relativo ao USceneComponent. Posicao relativa do componente para o seu parent. Layout FVector (3 floats): +0x218 X, +0x21C Y, +0x220 Z. |
| RelativeScale3D | 0x290 | uintptr_t | Offset relativo ao USceneComponent. Escala em tres dimensoes. Validado duas vezes: (1) reflexao viva diz 0x290; (2) checagem semantica — 0x290 le (1,1,1) em 10/10 componentes, enquanto 0x230/0x248/0x2A8 leem (1,1,1) em 0/10. O header antigo (0x230) apontava dentro da rotacao relativa; escrever ali corrompia orientacao. Logo 0x290 e o CORRETO. Layout: +0x290 X, +0x294 Y, +0x298 Z. |
| Player | 0x7C0 | uintptr_t | Offset relativo ao APawn. Ponteiro para o PlayerController que controla este pawn. Essencial para ESP (sem ele nao ha nome, equipe, visibilidade do jogador). |
| AcknowledgedPawn | 0x7C8 | uintptr_t | Offset relativo ao PlayerController. O pawn efetivamente controlado pelo jogador (possui controle input). Diferente do Pawn geral. |
| PlayerCameraManager | 0x7E0 | uintptr_t | Offset relativo ao PlayerController. Gerencia a camera do jogador (FOV, visibilidade, camera shake). Mutavel: muda quando o build muda. O runtime tem scan de calibracao (cam-scan) como seguranca: se o build mudar, reencontra e loga a base correta. |

---

### Sessao 4 — Camera e Visao (CameraComponent)

Offsets relacionados a configuracao de camera e visao do jogador.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| ViewTarget | 0x7A0 | uintptr_t | Offset relativo ao PlayerCameraManager. Alvo que a camera esta olhando (pawn, spectator, etc). Historico: em 03/11 era 0x1D00 e estava MORTO (0x80 bytes sem coordenada de mundo, log "semCam=600+"). Achado por varredura: FTViewTarget comeca em 0x7A0 e POV em 0x7A0+0x10 = 0x7B0. Tres confirmacoes independentes: loc a 427 do pawn proprio, fov=90.00, rot=(0.49,41.77) IDENTICO ao ControlRotation do PlayerController (0x208). Rede de seguranca runtime: cam-scan. |
| CameraCachePrivate | 0x7A0 | uintptr_t | Offset relativo ao PlayerCameraManager (mesmo que ViewTarget). Endereco exato da cache privada de coordenadas de mundo. Estrutura FTViewTarget: 0x7A0 inicio, 0x7A0+0x10 = 0x7B0 POV (localizacao e rotacao). |
| POV | 0x10 | uintptr_t | Offset relativo a ViewTarget + 0x10. Estrutura POV com localizacao, rotacao e FOV. Layout do dump de reflexao (MinimalViewInfo): Location=0x00, Rotation=0x18, FOV=0x30, DesiredFOV=0x34. Rotacao vai de 0x18 ate 0x2F (24 bytes = FRotator3d = 3 doubles UE5 LWC, nao 3 floats). Nota: leitura float[3] desse bloco distorca pitch/yaw (pitch vira LOW dword ~0.00, yaw vira HIGH dword 1..4). Isso prendeu o aimbot (err=(-159,5) eterno sem camera mudar). Duas variantes de layout decididas em runtime por teste cruzado de rotacao+FOV: POVRotation=0x18 (3 doubles), POVFOV=0x30 (float), POVRotationF=0x18 (float[3]), POVFOVF=0x24 (float). |
| POVLocation | 0x0 | uintptr_t | Offset relativo a POV. Localizacao da camera. |
| POVRotation | 0x18 | uintptr_t | Offset relativo a POV. Rotacao em 3 doubles (24 bytes): pitch, yaw, roll. Nota: mesma distorcao de leitura float[3] do POV — prendeu o aimbot. Variante POVRotationF=0x18 (float[3]) declarada porque a leitada decide em runtime. |
| POVFOV | 0x30 | uintptr_t | Offset relativo a POV. Valor float do FOV da camera. Variante antiga em 0x24 (POVFOVF) declarada porque a leitada decide em runtime qual layout vale. |

---

### Sessao 5 — PlayerState e Informacoes do Jogador

Offsets que definem o estado do jogador, time, herois, etc.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| PlayerNamePrivate | 0x858 | uintptr_t | MOVIDO 06/12 (audit ao vivo confirmou; antigo 0x7B8 morreu). Em S10.5 o campo FString PlayerNamePrivate mudou de 0x7C0 para 0x858. O decoder antigo lia ponteiro em +0 e os 4 bytes baixos viravam Length, rejeitando TODO nome (ESP sem nome). Prova ao vivo: marvel-esp --psdump mostrou psraw-nome ... +0x7B8 raw=90555B9C720100001500 -> DESKTOP-L6GCMKD-44DC. Estrutura FString {ptr,num,max}: +0x00 ptr TCHAR, +0x08 ArrayNum, +0x0C ArrayMax. |
| MarvelCharacter | 0x818 | uintptr_t | Offset relativo a AMarvelPlayerState. ID unico do heroi Marvel controlado. Validado por reflexao viva (probe_reflect --props PlayerState). |
| UID | 0x820 | uintptr_t | Offset relativo a AMarvelPlayerState. ID unico do jogador (nao confundir com heroi ID). |
| OriginalTeamID | 0x838 | int32 | Offset relativo a AMarvelPlayerState. ID original da equipe. Usado para CHECK de time (aliado vs inimigo). |
| BattleSide | 0x83C | enum (EBattleSide) | Offset relativo a AMarvelPlayerState. Define se o jogador esta no side A ou B. Usado para logica de equipe e condicoes de jogo. |
| bIsAlive | 0x850 | bool | Offset relativo a AMarvelPlayerState. Verdadeiro se o heroi esta vivo, falso se morto ou respawning. Um dos mais importantes para ESP. Validado em 10/10 testes. Versao: saiu do PlayerState no S10.5; agora e propriedade de Marvel.MarvelBaseAbilitySystemComponent e se le pelo ASC do boneco. Variantes S10.5: bCanChooseHero=0x851, OnlineStatus=0x854. |
| SelectedHeroID | 0x8A8 | uintptr_t | Offset relativo a AMarvelPlayerState. ID do heroi selecionado/controlado. Confirmado em tempo de execucao. Variantes S10.5: HeroID_Controlled=0x8B4, SelectedHeroUID=0x8B0, SculptID=0x8B8, ShowHeroID=0x940. |
| HeroID_Controlled | 0x8B4 | uintptr_t | Offset relativo a AMarvelPlayerState. Versao S10.5 do SelectedHeroID. Inserido no S10.5 com novos campos de skin e bond. |
| TeamComponent | 0x0A20 | uintptr_t | Offset relativo a AMarvelPlayerState. Ponteiro para componente de equipe do heroi. MOVIDO neste build. O delta +0x280 derivado do dump antigo S1_2 QUEBRA a partir de 0x8AC — o S10.5 inseriu VirtualSelectedHeroID, CustomSkinID, BondIDsMap etc. Valores lidos do dump S10.5 direto, nunca extrapolados. |
| TeamState | 0x0DE0 | uintptr_t | Offset relativo a AMarvelPlayerState. Enum EBattleState com estado atual da equipe. Usado para vitoria/derrota, objetivos. S10.5: valor e so o inicio; delta +0x280 do dump antigo quebra a partir de 0x8AC. |

---

### Sessao 6 — Estatisticas de Exibicao no ESP (S10.5)

Estatisticas adicionadas no update S10.5. Fonte: dump de reflexao COM PROPRIEDADES do build vivo (S10.5, 5.3.2-3922109) em C:\Dumper-7\...-Marvel\GObjects-Dump-WithProperties.txt, bloco Class Marvel.MarvelPlayerState. Ancoras validadas ao vivo batem exatamente: bIsAlive 0x850, SelectedHeroID 0x8A8, HeroID_Controlled 0x8B4, TeamComponent 0xA20. O delta +0x280 do dump antigo S1_2 quebra a partir de 0x8AC; valores lidos do dump S10.5 direto.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| bCanChooseHero | 0x851 | bool S10.5 | Define se o jogador pode escolher um heroi novo. |
| OnlineStatus | 0x854 | enum S10.5 | Status de conexao online/offline do jogador. Campo adicionado no S10.5. |
| SelectedHeroUID | 0x8B0 | int32 S10.5 | ID unico do heroi selecionado na versao S10.5. |
| SculptID | 0x8B8 | int32 S10.5 | ID da skin/escultura do heroi. Campo adicionado no S10.5. |
| ShowHeroID | 0x940 | int32 S10.5 | Define se e como o ID do heroi sera mostrado no ESP (visibilidade e formato). |
| AIDifficulty | 0x998 | int32 S10.5 | Dificuldade da AI para heroi controlado por IA. Valores tipicos: 0=facil, 1=medio, 2=hard. |
| IsTrainAI | 0x99C | bool S10.5 | Verdadeiro se o heroi e uma AI de treinamento. |
| CharacterReSpawnTime | 0x9A0 | int64 S10.5 | Tempo em milliseconds para o heroi reaparecer apos morte. |
| KillScore | 0x9F0 | int32 S10.5 | Quantidade de kills do jogador (contador acumulado). |
| DeathScore | 0x9F4 | int32 S10.5 | Quantidade de mortes do jogador. |
| AssistScore | 0x9F8 | int32 S10.5 | Quantidade de assistencias do jogador. |
| KillStreak | 0x9FC | int32 S10.5 | Kills seguidas atuais. Resetado quando o jogador morre. |
| GameplayScore | 0xA00 | int32 S10.5 | Score total de gameplay (soma de todas as acoes). |
| GameplayRank | 0xA04 | int32 S10.5 | Rank atual do jogador na ladder. |
| TotalDamage | 0xA08 | float S10.5 | Dano total causado pelo jogador durante a partida (pontos de dano acumulados). |
| TotalHeal | 0xA0C | float S10.5 | Cura total feita pelo jogador (pontos de cura acumulados). |
| MainHitRate | 0xA14 | float S10.5 | Taxa de acerto do ataque principal (0.0 a 1.0). |
| TotalHeroDamage | 0xA18 | float S10.5 | Dano total causado a herois inimigos (so a herois, nao a estruturas). |
| LastBlowHero | 0xA1C | int32 S10.5 | ID do ultimo heroi que recebeu o golpe final (kill stealing). Usado para tracking de kills. |
| BattleUID | 0xA28 | int32 S10.5 | ID unico da batalha atual (identifica sessao de batalha especifica). |

---

### Sessao 7 — ASC (Ability System Component) e LivingState

Offsets relacionados ao sistema de atributos e estado de vida. Em S10.5, o LivingState saiu do PlayerState e agora e propriedade do ASC do boneco.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| ASC_LivingState | 0x5AF0 | enum (uint8) | Offset relativo ao ASC do boneco. Estado de vida do personagem. Historico: em 2026-10-20 mudou de 0x5A38 para 0x5AF0. Delta do bloco ASC: +0xB8 (SpawnedAttributes 0x3DC8->0x3E80, LivingState 0x5A38->0x5AF0). Exige leitura extra via ASC do boneco, nao via PlayerState direto. |
| AbilitySystemComponent | 0x1B20 | uintptr_t | Offset relativo a AMarvelBaseCharacter. MOVIDO 06/12 (classe MarvelAbilitySystemCom no slot). |
| SpawnedAttributes | 0x3F28 | uintptr_t | Offset relativo ao AbilitySystemComponent. TArray<UAttributeSet*> — array de ponteiros para atributos ativos. MOVIDO 06/12: antigo slot 0x3E80 (nao le mais array), novo 0x3F28 (le TArray cujo elemento e classe MarvelAttributeSet). Estrutura FGameplayAttributeData: pad[8] + BaseFloat + CurrentFloat (0x10 total). Os quatro slots abaixo estao DENTRO do UAttributeSet (header UObject 0x28 + campos) e continuam semente; o ESP re-resolve Health/MaxHealth por reflexao (ReflFindInStruct) a cada boot. |
| AttributeSetHealth | 0x48 | float | Dentro de UAttributeSet: Health.BaseValue (vida maxima base). |
| AttributeSetHealthCur | 0x4C | float | Dentro de UAttributeSet: Health.CurrentValue (vida atual). |
| AttributeSetMaxHealth | 0x58 | float | Dentro de UAttributeSet: MaxHealth.BaseValue (vida maxima base). Usado para calcular porcentagem de vida. |
| AttributeSetMaxHealthCur | 0x5C | float | Dentro de UAttributeSet: MaxHealth.CurrentValue (vida maxima corrente). Usado para calcular porcentagem de vida atual. |

---

### Sessao 8 — Skeletal Mesh / Bones (USkeletalMeshComponent)

Offsets para leitura de ossos e malha skeletal. Alguns movidos nesta build (2026-10-20), provado por probe_reflect --sem.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| SkeletalMeshAsset | 0x8B8 | uintptr_t | Offset relativo ao USkeletalMeshComponent. Asset do skeletal mesh. Historico: em 03/11 era 0x0CE0 e estava MORTO (lia 0x2 = lixo); cadeia de ossos perdia o Skeleton e ESP ficava sem hierarquia mesmo com mesh certo. Valor medido ao vivo pelo scan SkeletonViaAsset: mesh+0x8B8. Scan continua no runtime como rede de seguranca (log "asset MOVIDO"). |
| CachedBoneSpaceTransforms | 0x0E68 | uintptr_t | Offset relativo ao USkeletalMeshComponent. Transformacoes dos ossos no espaco local (cadeia de parentes). |
| CachedComponentSpaceTransforms | 0x0E78 | uintptr_t | Offset relativo ao USkeletalMeshComponent. Transformacoes do componente no space de componente. Usado para conversoes de coordenadas entre espacos. |
| CSTStrideLWC | 0x60 | uintptr_t | Offset relativo aos dados de transform. FTransform double (quat 0x20 + trans 0x18 + scale 0x18 + pad). Total 80 bytes. Usado para iteracao otimizada de bones. Nota: leitura float[3] distorca pitch/yaw (mesmo problema do POV). |
| CSTTranslationOffset | 0x20 | uintptr_t | Offset relativo aos dados de transform. Translacao dentro de FTransform LWC. |
| SkeletalMeshSkeleton | 0x108 | uintptr_t | Offset relativo ao USkeletalMesh. CONFIRMADO ao vivo pelo scan SkeletonViaAsset. Historico: em 03/11 era 0x0CE0 e MORTO. Prova: array em skeleton+0x70 tem 574 nos de 0x10 bytes, FName em +0x00, int32 pai em +0x0C, pai[i] < i, raiz = -1 nos 64 primeiros nos (Root, pelvis, spine_01). Em +0x40 ha array de 574 ints zerados (indices ordenados) — o que o ESP lia antes, por isso cadeia saia errada para herois com >512 ossos. Layout: skeleton+0x108 ponteiro skeleton, skeleton+0x70 FBoneNode[574] stride 0x10. |
| SkeletonBoneTree | 0x70 | uintptr_t | Offset relativo ao skeleton. FBoneNode[574], stride 0x10. Cada bone: FName em +0x00, int32 pai em +0x0C (pai[i] < i), raiz = -1 nos 64 primeiros nos. Em +0x40 array de 574 ints zerados. Importante: o ESP leu antes +0x40 e por isso a cadeia saia errada/nao resolvida para herois com >512 ossos. Este offset (0x70) e o CORRETO para leitura completa da cadeia de ossos. Total: 574 * 16 = 9184 bytes. |

---

### Sessao 9 — FName e GObjects (Estruturas de Suporte)

Offsets que suportam o sistema de nomes e tabelas de objetos.

| Offset | Valor | Tipo | Descricao |
|--------|-------|------|-----------|
| FNamePoolBlocksArray | 0x10 | uintptr_t | Offset relativo ao GNamePool. Array de ponteiros para blocos do name pool. Usado internamente para resolucao de FNames. Layout: +0x10 ponteiro para primeiro bloco do NamePool. |
| GObjectsChunkSize | 0x20000 | int | Tamanho do chunk de GObjects em bytes: 0x20000 (200KB). Cada chunk 0x20000 bytes, cada item 0x20 bytes (32 bytes), total 0x20000 / 0x20 = 4096 items por chunk. Usado para iteracao sobre GObjects. |
| GObjectsItemSize | 0x20 | int | Tamanho de cada item em GObjects: 0x20 bytes (32 bytes). Estrutura do item: +0x00 ponteiro prox, +0x08 hash/indice nome, +0x10 flags. Usado para iteracao sobre GObjects. |

---

## Notas finais

- Este arquivo foi reorganizado para que offsets.hpp contem apenas declaracoes, tipos e cabeçalho de projeto. Toda a documentacao descritiva (o que cada offset faz, como foi validado, historico de mudancas de build e notas de seguranca runtime) esta neste README.md.
- Caso o jogo receba um novo patch/build, offsets marcados MOVIDO serao automaticamente re-scaneados pelo auto_update.hpp no boot, logando as novas bases encontradas.
- Consulte este README.md para o historico completo de mudancas e notas de validacao de cada offset antes de adaptar para uma nova build.
