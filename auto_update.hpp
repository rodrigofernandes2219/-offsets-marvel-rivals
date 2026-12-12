#pragma once
// ---------------------------------------------------------------------------
// AUTO-UPDATE dos estaticos do marvel-esp (GWorld + NamePool/FNamePool) — v2.
//
// v2 (durabilidade maxima):
//   1. fingerprint do build em disco (TimeDateStamp^CheckSum^(SizeOfImage<<1)).
//   2. cache MULTI-BUILD: ate 8 fingerprints no arquivo, escrita atomica
//      (tmp + MoveFileEx) e TODOS os RVAs checados contra a faixa .data/.bss
//      do PE antes de usar (cache corrompido/fora de faixa = descartado, nunca
//      aplicado). Arquivo v1 (formato antigo) continua legivel e e migrado
//      para v2 no primeiro save.
//   3. MEMO em memoria: os candidatos do pattern scan desta instancia ficam
//      guardados — se a validacao falhar (jogo em loading) o retry NAO paga
//      outro scan de 20-40 s, so revalida (~ms).
//   4. resolve() testa fontes em ordem: cache -> memo -> scan; cada fonte passa
//      pela MESMA validacao viva (cadeia world->gi->lp->pc + decode do
//      NamePool). Nada e aplicado sem validacao.
//   5. BOOT RETRY (main): valida varias vezes com 5 s de intervalo ate 180 s —
//      world ainda subindo nao pode quebrar a sessao.
//   6. WATCHDOG em runtime (ReaderThread, a cada 30 s): revalida a cadeia e o
//      NamePool; se ficarem mortos >90 s (transitorio de mapa dura segundos),
//      re-resolve em BACKGROUND com cooldown de 10 min. Off:: novos valem ja no
//      proximo ciclo (ReadCycle rele base+Off::GWorld todo ciclo).
//
// Resultado: proximo patch do jogo = boot detecta fp novo, re-escaneia sozinho,
// revalida ao vivo e regrava o cache; se algo morrer depois, o watchdog cura.
// ---------------------------------------------------------------------------
#include "comm.hpp"
#include "offsets.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace mrv::au
{
	// ---------------------------------------------------------------- pe/file
	struct Section
	{
		char name [ 9 ] = {};
		std::uint32_t va = 0, vsz = 0, raw = 0, rsz = 0;
	};

	struct PeInfo
	{
		std::string path;
		std::uint32_t timeDateStamp = 0, checkSum = 0, sizeOfImage = 0;
		std::uint64_t fingerprint = 0;
		std::vector<Section> secs;

		const Section* find( const char* n ) const
		{
			for ( const auto& s : secs )
				if ( !strcmp( s.name , n ) )
					return &s;
			return nullptr;
		}
	};

	struct Cand
	{
		std::uint32_t rva = 0, refs = 0, ip = 0;
		// mov=carrega o VALOR (e assim que se ve um UWorld* GWorld);
		// lea=carrega o ENDERECO (FNamePool e usado por endereco). Separar os dois
		// deixa o GWorld fora da avalanche de vtables/strings que o lea traz.
		std::uint32_t movRefs = 0, leaRefs = 0;
	};

	// RVAs de globais vivem em .data/.bss (virtual size cobre o .bss).
	inline bool in_data_range( const PeInfo& pe , std::uint32_t rva )
	{
		const Section* d = pe.find( ".data" );
		return d && rva >= d->va && rva + 0x20 <= d->va + d->vsz;
	}

	// Caminho do exe do jogo: QueryFullProcessImageName no pid (funciona mesmo
	// com o jogo elevado -- PROCESS_QUERY_LIMITED e permitido), com fallback
	// pro install padrao da Steam.
	inline bool locate_game_exe( std::string& out )
	{
		out.clear( );
		if ( mrv::comm::process_id > 0 )
		{
			HANDLE h = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION , FALSE ,
				( DWORD ) mrv::comm::process_id );
			if ( h )
			{
				wchar_t w [ MAX_PATH ] = {};
				DWORD n = MAX_PATH;
				const BOOL ok = QueryFullProcessImageNameW( h , 0 , w , &n );
				CloseHandle( h );
				if ( ok && n )
				{
					char a [ MAX_PATH ] = {};
					WideCharToMultiByte( CP_ACP , 0 , w , -1 , a , MAX_PATH , nullptr , nullptr );
					out = a;
					return true;
				}
			}
		}
		static const char* kFallbacks [ ] = {
			"C:\\Program Files (x86)\\Steam\\steamapps\\common\\MarvelRivals\\MarvelGame\\Marvel\\Binaries\\Win64\\Marvel-Win64-Shipping.exe",
			"C:\\Program Files\\Steam\\steamapps\\common\\MarvelRivals\\MarvelGame\\Marvel\\Binaries\\Win64\\Marvel-Win64-Shipping.exe",
		};
		for ( const char* p : kFallbacks )
			if ( GetFileAttributesA( p ) != INVALID_FILE_ATTRIBUTES )
			{
				out = p;
				return true;
			}
		return false;
	}

	inline bool read_pe( const std::string& path , PeInfo& pe )
	{
		pe = PeInfo{ };
		pe.path = path;
		std::ifstream f( path , std::ios::binary );
		if ( !f )
			return false;
		unsigned char hdr [ 0x1000 ] = {};
		f.read( reinterpret_cast<char*>( hdr ) , sizeof( hdr ) );
		if ( f.gcount( ) < 0x200 )
			return false;
		if ( hdr [ 0 ] != 'M' || hdr [ 1 ] != 'Z' )
			return false;
		std::uint32_t lfanew = 0;
		memcpy( &lfanew , hdr + 0x3C , 4 );
		if ( lfanew + 0x60 > sizeof( hdr ) || hdr [ lfanew ] != 'P' || hdr [ lfanew + 1 ] != 'E' )
			return false;
		const std::uint32_t coff = lfanew + 4;
		std::uint16_t nsec = 0 , optsz = 0;
		memcpy( &nsec , hdr + coff + 2 , 2 );
		memcpy( &pe.timeDateStamp , hdr + coff + 4 , 4 );
		memcpy( &optsz , hdr + coff + 16 , 2 );
		const std::uint32_t opt = coff + 20;
		if ( opt + optsz > sizeof( hdr ) )
			return false;
		memcpy( &pe.sizeOfImage , hdr + opt + 0x38 , 4 );
		memcpy( &pe.checkSum , hdr + opt + 0x40 , 4 );
		const std::uint32_t secoff = opt + optsz;
		for ( int i = 0; i < nsec; ++i )
		{
			const std::uint32_t s = secoff + ( std::uint32_t ) i * 40;
			if ( s + 40 > sizeof( hdr ) )
				return false;
			Section sec;
			memcpy( sec.name , hdr + s , 8 );
			sec.name [ 8 ] = 0;
			memcpy( &sec.vsz , hdr + s + 8 , 4 );
			memcpy( &sec.va , hdr + s + 12 , 4 );
			memcpy( &sec.rsz , hdr + s + 16 , 4 );
			memcpy( &sec.raw , hdr + s + 20 , 4 );
			pe.secs.push_back( sec );
		}
		// Fingerprint: os tres campos que mudam em QUALQUER rebuild do jogo.
		pe.fingerprint = ( ( std::uint64_t ) pe.timeDateStamp << 32 ) ^ pe.checkSum ^
			( ( std::uint64_t ) pe.sizeOfImage << 1 );
		return true;
	}

	// ------------------------------------------------- pattern scan (.text)
	// Port fiel de marvel/scan_xor_globals2.py: mov r64,[rip+disp32] (REX 48/4C
	// 8B /r) e mov r32,[rip+disp32] (8B /r), alvo dentro de .data (va..va+vsz,
	// a virtual size cobre o .bss). Os 2 ultimos bytes do padrao sao o modrm do
	// RIP-rel (mod=00 rm=101 -> 05/0D/15/1D/2D/35/3D).
	inline bool scan_globals( const PeInfo& pe , std::vector<Cand>& out , long long* pMs )
	{
		out.clear( );
		if ( pMs )
			*pMs = 0;
		const Section* txt = pe.find( ".text" );
		const Section* data = pe.find( ".data" );
		if ( !txt || !data || !txt->rsz )
			return false;

		const ULONGLONG t0 = GetTickCount64( );
		std::ifstream f( pe.path , std::ios::binary );
		if ( !f )
			return false;
		std::vector<unsigned char> text( txt->rsz );
		f.seekg( txt->raw , std::ios::beg );
		f.read( reinterpret_cast<char*>( text.data( ) ) , txt->rsz );
		if ( f.gcount( ) != ( std::streamsize ) txt->rsz )
			return false;

		struct LoadPat { const char* pat; bool lea; };
		static const LoadPat kLoads [ ] = {
			{ "\x48\x8B\x05" , false } , { "\x48\x8B\x0D" , false } , { "\x48\x8B\x15" , false } ,
			{ "\x48\x8B\x1D" , false } , { "\x48\x8B\x2D" , false } , { "\x48\x8B\x35" , false } ,
			{ "\x48\x8B\x3D" , false } ,
			{ "\x4C\x8B\x05" , false } , { "\x4C\x8B\x0D" , false } , { "\x4C\x8B\x15" , false } ,
			{ "\x4C\x8B\x1D" , false } , { "\x4C\x8B\x2D" , false } , { "\x4C\x8B\x35" , false } ,
			{ "\x4C\x8B\x3D" , false } ,
			{ "\x8B\x05" , false } , { "\x8B\x0D" , false } , { "\x8B\x15" , false } ,
			{ "\x8B\x1D" , false } , { "\x8B\x35" , false } , { "\x8B\x3D" , false } ,
			// LEA rip-relative: e a forma como quase todo call-site de FNamePool
			// (e de qualquer objeto global grande) e compilado. Sem isso o pool
			// simplesmente NAO aparece na lista e o boot cai na caminhada de .data.
			{ "\x48\x8D\x05" , true } , { "\x48\x8D\x0D" , true } , { "\x48\x8D\x15" , true } ,
			{ "\x48\x8D\x1D" , true } , { "\x48\x8D\x25" , true } , { "\x48\x8D\x2D" , true } ,
			{ "\x48\x8D\x35" , true } , { "\x48\x8D\x3D" , true } ,
			{ "\x4C\x8D\x05" , true } , { "\x4C\x8D\x0D" , true } , { "\x4C\x8D\x15" , true } ,
			{ "\x4C\x8D\x1D" , true } , { "\x4C\x8D\x25" , true } , { "\x4C\x8D\x2D" , true } ,
			{ "\x4C\x8D\x35" , true } , { "\x4C\x8D\x3D" , true } ,
		};
		const std::uint32_t dataLo = data->va;
		const std::uint32_t dataHi = data->va + data->vsz;
		const unsigned char* hay = text.data( );
		const std::size_t hn = text.size( );

		std::unordered_map<std::uint32_t , Cand> hits;
		hits.reserve( 1 << 16 );
		std::uint64_t totalLoads = 0;

		// Passada unica em .text (muito mais rapida que 35 passadas separadas):
		//   48/4C 8B [mod=00,rm=101] disp32 -> MOV reg, [rip+disp32]
		//   8B       [mod=00,rm=101] disp32 -> MOV reg32, [rip+disp32]
		//   48/4C 8D [mod=00,rm=101] disp32 -> LEA reg, [rip+disp32]
		for ( std::size_t pos = 0; pos + 7 <= hn; ++pos )
		{
			const unsigned char b0 = hay [ pos ];
			std::size_t plen = 0;
			bool isLea = false;
			if ( b0 == 0x48 || b0 == 0x4C )
			{
				const unsigned char b1 = hay [ pos + 1 ];
				if ( b1 != 0x8B && b1 != 0x8D ) continue;
				if ( ( hay [ pos + 2 ] & 0xC7 ) != 0x05 ) continue;
				plen = 3;
				isLea = ( b1 == 0x8D );
			}
			else if ( b0 == 0x8B )
			{
				if ( ( hay [ pos + 1 ] & 0xC7 ) != 0x05 ) continue;
				plen = 2;
				isLea = false;
			}
			else
			{
				continue;
			}

			std::int32_t disp = 0;
			memcpy( &disp , hay + pos + plen , 4 );
			const std::uint32_t rip = txt->va + ( std::uint32_t ) pos + ( std::uint32_t ) plen + 4;
			const std::int64_t tgtS = ( std::int64_t ) rip + disp;
			if ( tgtS >= 0 )
			{
				const std::uint32_t tgt = ( std::uint32_t ) tgtS;
				if ( tgt >= dataLo && tgt < dataHi )
				{
					++totalLoads;
					Cand& c = hits [ tgt ];
					if ( !c.refs )
					{
						c.rva = tgt;
						c.ip = txt->va + ( std::uint32_t ) pos;
					}
					++c.refs;
					if ( isLea )
						++c.leaRefs;
					else
						++c.movRefs;
				}
			}
		}

		out.reserve( hits.size( ) );
		for ( const auto& kv : hits )
			out.push_back( kv.second );
		std::sort( out.begin( ) , out.end( ) ,
			[]( const Cand& a , const Cand& b ) { return a.refs > b.refs; } );
		if ( pMs )
			*pMs = ( long long ) ( GetTickCount64( ) - t0 );
		( void ) totalLoads;
		return !out.empty( );
	}

	// ------------------------------------------------------ validacao viva
	struct WorldChk
	{
		bool ok = false;
		std::uintptr_t world = 0, gi = 0, lp = 0, pc = 0;
		std::uintptr_t level = 0;
		std::int32_t lpCnt = 0;
		const char* fail = "";
	};

	// Cadeia estrita usada pelo proprio ReadCycle: world -> OwningGameInstance
	// -> LocalPlayers[] -> ULocalPlayer -> PlayerController.
	// O primeiro degrao (PersistentLevel) e o que mata cache velho: um RVA de
	// GWorld antigo ainda aponta para uma pagina legivel com offsets "plausi-
	// veis" (05/12: 0x100AEDC0 passou em world/gi/lp/pc e o ESP inteiro leu
	// level=0x0, pcm=0x0 e nenhum jogador em partida). Um mundo EXISTENTE SEM
	// nivel carregado nao existe nesta engine, entao nivel nulo = candidato
	// morto e o resolve() cai no pattern scan.
	inline WorldChk check_world_chain( std::uintptr_t base , std::uintptr_t gworldRva )
	{
		WorldChk c;
		if ( !mrv::comm::try_read<std::uintptr_t>( base + gworldRva , c.world ) ||
			 !mrv::comm::is_valid( c.world ) )
		{
			c.fail = "world-ptr";
			return c;
		}
		if ( !mrv::comm::try_read<std::uintptr_t>( c.world + Off::PersistentLevel , c.level ) ||
			 !mrv::comm::is_valid( c.level ) )
		{
			c.fail = "persistent-level";
			return c;
		}
		if ( !mrv::comm::try_read<std::uintptr_t>( c.world + Off::OwningGameInstance , c.gi ) ||
			 !mrv::comm::is_valid( c.gi ) )
		{
			c.fail = "game-instance";
			return c;
		}
		std::uintptr_t lpArr = 0;
		if ( !mrv::comm::try_read<std::uintptr_t>( c.gi + Off::LocalPlayers , lpArr ) ||
			 !mrv::comm::is_valid( lpArr ) ||
			 !mrv::comm::try_read<std::int32_t>( c.gi + Off::LocalPlayers + 8 , c.lpCnt ) ||
			 c.lpCnt <= 0 || c.lpCnt > 8 )
		{
			c.fail = "local-players";
			return c;
		}
		if ( !mrv::comm::try_read<std::uintptr_t>( lpArr , c.lp ) ||
			 !mrv::comm::is_valid( c.lp ) )
		{
			c.fail = "local-player-ptr";
			return c;
		}
		std::uintptr_t pc = 0;
		if ( !mrv::comm::try_read<std::uintptr_t>( c.lp + Off::PlayerController , pc ) ||
			 !mrv::comm::is_valid( pc ) )
		{
			c.fail = "player-controller";
			return c;
		}
		c.pc = pc;
		c.ok = true;
		return c;
	}

	// NamePool (FNamePool UE5) — mesmo teste do InitNamePool do main: cabeca
	// plausivel, array de blocos inline em +0x10 e decode com auto-indice
	// batendo ("None"/"ByteProperty"/"IntProperty" — registrados na inicializa-
	// cao fixa do engine, antes de qualquer conteudo do jogo).
	inline bool validate_namepool( std::uintptr_t base , std::uintptr_t rva )
	{
		unsigned char head [ 0x20 ] = {};
		if ( !mrv::comm::read_buf( base + rva , head , sizeof( head ) ) )
			return false;
		std::uint32_t maxIdx = 0 , cursor = 0;
		std::uintptr_t blk0 = 0;
		memcpy( &maxIdx , head + 8 , 4 );
		memcpy( &cursor , head + 0xC , 4 );
		memcpy( &blk0 , head + 0x10 , 8 );
		if ( maxIdx < 1 || maxIdx > 0x4000 || cursor < 1 || cursor > 0x40000u ||
			 !mrv::comm::is_valid( blk0 ) )
			return false;

		const std::uintptr_t arr = base + rva + 0x10;
		const int nn = ( int ) maxIdx + 1;
		std::vector<std::uintptr_t> blocks( nn , 0 );
		int valid = 0;
		for ( int at = 0; at < nn; at += 64 )
		{
			const int n = ( nn - at < 64 ) ? ( nn - at ) : 64;
			std::vector<unsigned char> raw( n * 8 , 0 );
			if ( !mrv::comm::read_buf( arr + ( std::uintptr_t ) at * 8 , raw.data( ) ,
				 ( DWORD ) raw.size( ) ) )
				break;
			for ( int k = 0; k < n; ++k )
			{
				std::uintptr_t v = 0;
				memcpy( &v , raw.data( ) + k * 8 , 8 );
				if ( mrv::comm::is_valid( v ) ) { blocks [ at + k ] = v; ++valid; }
			}
		}
		if ( valid < 2 )
			return false;

		auto entry = [ & ] ( std::int32_t idx , std::string& s ) -> bool
		{
			s.clear( );
			if ( idx < 0 )
				return false;
			const int chunk = idx >> 16;
			if ( chunk >= ( int ) blocks.size( ) || !mrv::comm::is_valid( blocks [ chunk ] ) )
				return false;
			const std::uintptr_t ea = blocks [ chunk ] + ( std::uintptr_t ) ( idx & 0xFFFF ) * 4;
			unsigned char raw [ 0x70 ] = {};
			if ( !mrv::comm::read_buf( ea , raw , sizeof( raw ) ) )
				return false;
			std::int32_t self = 0;
			memcpy( &self , raw , 4 );
			if ( self != idx )
				return false;
			std::uint16_t hdrv = 0;
			memcpy( &hdrv , raw + 4 , 2 );
			const int len = hdrv >> 1;
			if ( len <= 0 || len > 48 )
				return false;
			const bool wide = ( hdrv & 0x8000 ) != 0;
			char buf [ 64 ] = {};
			for ( int i = 0; i < len; ++i )
			{
				const unsigned char lo = raw [ 6 + i * ( wide ? 2 : 1 ) ];
				const unsigned char hi = wide ? raw [ 6 + i * 2 + 1 ] : 0;
				const unsigned char ch = hi ? '?' : lo;
				buf [ i ] = ( ch < 32 || ch > 126 ) ? '?' : ( char ) ch;
			}
			buf [ len ] = 0;
			s = buf;
			return true;
		};
		std::string n0 , n3 , n8;
		return entry( 0 , n0 ) && n0 == "None" &&
			entry( 3 , n3 ) && n3 == "ByteProperty" &&
			entry( 8 , n8 ) && n8 == "IntProperty";
	}

	// fallback quando o ranking nao contem o NamePool: caminha .data/.bss de 8
	// em 8 com filtro de cabeca (1 read) e so faz o decode completo no que
	// passar. Custo ~1 read por slot alinhado, uma unica vez por patch.
	inline bool namepool_walk_data( std::uintptr_t base , const PeInfo& pe , std::uint32_t& outRva )
	{
		const Section* data = pe.find( ".data" );
		if ( !data )
			return false;
		const std::uint32_t lo = data->va , hi = data->va + data->vsz;
		// Leitura em blocos: o driver entrega ate 0x200 bytes por IOCTL. Testar
		// cada slot de 8 dentro do bloco cobre o mesmo espaco da caminhada slot a
		// slot com ~1/64 das leituras (a versao antiga levava >30 min no .data
		// deste build e o boot ficava congelado no scan).
		const std::size_t kChunk = 0x200;
		const ULONGLONG t0 = GetTickCount64( );
		unsigned tried = 0 , heads = 0 , reads = 0;
		std::vector<unsigned char> buf( kChunk + 0x20 , 0 );
		for ( std::uint32_t rva = lo; rva + 0x20 <= hi; rva += ( std::uint32_t ) kChunk )
		{
			const std::size_t want = ( rva + buf.size( ) > hi )
				? ( std::size_t ) ( hi - rva ) : buf.size( );
			if ( want < 0x20 )
				break;
			if ( !mrv::comm::read_buf( base + rva , buf.data( ) , ( DWORD ) want ) )
			{
				if ( ( ++reads % 512u ) == 0u )
					mrv::logf( "AUTO" , "namepool walk: leitura falhou em 0x%X (falhas=%u)" ,
						rva , reads );
				continue;
			}
			for ( std::size_t off = 0; off + 0x20 <= want; off += 8 )
			{
				const unsigned char* head = buf.data( ) + off;
				std::uint32_t maxIdx = 0 , cursor = 0;
				std::uintptr_t blk0 = 0;
				memcpy( &maxIdx , head + 8 , 4 );
				memcpy( &cursor , head + 0xC , 4 );
				memcpy( &blk0 , head + 0x10 , 8 );
				++tried;
				if ( maxIdx < 1 || maxIdx > 0x4000 || cursor < 1 || cursor > 0x40000u ||
					 !mrv::comm::is_valid( blk0 ) )
					continue;
				++heads;
				if ( validate_namepool( base , rva + ( std::uint32_t ) off ) )
				{
					outRva = rva + ( std::uint32_t ) off;
					mrv::logf( "AUTO" , "namepool walk: achou 0x%X apos %u slots / %u heads / %llu ms" ,
						outRva , tried , heads ,
						( unsigned long long ) ( GetTickCount64( ) - t0 ) );
					return true;
				}
			}
			if ( ( ( rva - lo ) & 0x3FF000u ) == 0u )
			{
				mrv::logf( "AUTO" , "namepool walk: 0x%X de .data, %u slots, %u heads, %llu ms" ,
					rva , tried , heads , ( unsigned long long ) ( GetTickCount64( ) - t0 ) );
				// teto duro: sem match ate aqui, o caminho e o cache/re-scan
				// depois — nao deixar o overlay preso minutos num boot.
				if ( GetTickCount64( ) - t0 > 150000ull )
				{
					mrv::logf( "AUTO" , "namepool walk: estourou o orcamento de 150 s — abortando" );
					return false;
				}
			}
		}
		mrv::logf( "AUTO" , "namepool walk: .data inteiro sem match (%u slots, %u heads, %llu ms)" ,
			tried , heads , ( unsigned long long ) ( GetTickCount64( ) - t0 ) );
		return false;
	}

	// ----------------------------------------------------------------- cache
	// v3 multi-build: uma linha por fingerprint. v1/v2 legiveis (migrados no save).
	inline constexpr int kCacheVer = 3;
	inline constexpr int kCacheMaxBuilds = 8;

	struct Entry
	{
		std::uint64_t fp = 0, savedAt = 0;
		std::uint32_t gworld = 0, namepool = 0;
		// offsets de membros da cadeia de vida, resolvidos no vivo (medicao, nao SDK):
		// actor->ASC, ASC->TArray<UAttributeSet*>, set->Health.Current, set->MaxHealth.Base
		int asc = -1, sets = -1, hpCur = -1, hpMax = -1;
	};

	// fingerprint do build do jogo visto no ultimo resolve() — e a chave do cache
	// para quem quer gravar/ler offsets de membros depois do boot.
	inline std::uint64_t& seen_fp( )
	{
		static std::uint64_t f = 0;
		return f;
	}
	inline PeInfo& seen_pe( )
	{
		static PeInfo p;
		return p;
	}

	inline std::string cache_path( )
	{
		char exe [ MAX_PATH ] = {};
		DWORD n = GetModuleFileNameA( nullptr , exe , MAX_PATH );
		std::string p = ( n && n < MAX_PATH ) ? std::string( exe ) : std::string( "marvel-esp.exe" );
		const size_t slash = p.find_last_of( "\\/" );
		return ( slash == std::string::npos ? std::string( ) : p.substr( 0 , slash + 1 ) )
			+ "marvel-esp_offsets_cache.txt";
	}

	// Le tudo; mantem so entradas com fp+RVAs coerentes E dentro de .data/.bss
	// (PE passado como gabarito). Retorna true se alguma entrada foi aceita.
	// legacy=1 se o arquivo ainda era v1 (chamador pode migrar no primeiro save).
	inline bool load_entries( const PeInfo& pe , std::vector<Entry>& out , bool* legacy )
	{
		out.clear( );
		if ( legacy )
			*legacy = false;
		std::ifstream f( cache_path( ) );
		if ( !f )
			return false;
		int ver = 0;
		Entry leg;
		bool hasFp = false , hasGw = false , hasNp = false;
		std::string line;
		while ( std::getline( f , line ) )
		{
			while ( !line.empty( ) && ( line.back( ) == '\r' || line.back( ) == '\n' ) )
				line.pop_back( );
			if ( line.empty( ) || line [ 0 ] == '#' )
				continue;
			const size_t eq = line.find( '=' );
			if ( eq == std::string::npos )
				continue;
			const std::string k = line.substr( 0 , eq );
			const std::string v = line.substr( eq + 1 );
			try
			{
				if ( k == "ver" )
					ver = std::stoi( v );
				else if ( k == "entry" )
				{
					Entry e;
					unsigned long long gw = 0 , np = 0;
					int a = -1 , s = -1 , hc = -1 , hm = -1;
					const int got = sscanf( v.c_str( ) , "0x%llX 0x%llX 0x%llX %llu %d %d %d %d" ,
						 (unsigned long long*)&e.fp , &gw , &np ,
						 (unsigned long long*)&e.savedAt , &a , &s , &hc , &hm );
					if ( got >= 3 )
					{
						e.gworld = ( std::uint32_t ) gw;
						e.namepool = ( std::uint32_t ) np;
						// v1/v2 nao trazem os membros: ficam -1 (ausente)
						if ( got >= 8 ) { e.asc = a; e.sets = s; e.hpCur = hc; e.hpMax = hm; }
						out.push_back( e );
					}
				}
				else if ( k == "fp" ) { leg.fp = std::stoull( v , nullptr , 0 ); hasFp = true; }
				else if ( k == "gworld" ) { leg.gworld = ( std::uint32_t ) std::stoull( v , nullptr , 0 ); hasGw = true; }
				else if ( k == "namepool" ) { leg.namepool = ( std::uint32_t ) std::stoull( v , nullptr , 0 ); hasNp = true; }
				else if ( k == "saved_at" ) leg.savedAt = std::stoull( v , nullptr , 0 );
			}
			catch ( ... ) { }
		}
		if ( hasFp && hasGw && hasNp )
		{
			out.push_back( leg );
			if ( legacy )
				*legacy = ( ver != kCacheVer );
		}
		// filtro de sanidade: dentro de .data/.bss, RVAs distintos e nao-nulos
		std::vector<Entry> ok;
		for ( const Entry& e : out )
		{
			if ( !e.fp || !e.gworld || !e.namepool || e.gworld == e.namepool )
				continue;
			if ( !in_data_range( pe , e.gworld ) || !in_data_range( pe , e.namepool ) )
			{
				mrv::logf( "AUTO" , "cache: entrada fp=0x%016llX fora de .data " \
					"(gw=0x%X np=0x%X) — descartada" ,
					( unsigned long long ) e.fp , e.gworld , e.namepool );
				continue;
			}
			ok.push_back( e );
		}
		out = std::move( ok );
		return !out.empty( );
	}

	// Grava atomico (tmp + MoveFileEx), faz upsert do entry atual, ordena por
	// recencia e mantem os ultimos kCacheMaxBuilds.
	inline void save_cache( const PeInfo& pe , const Entry& cur )
	{
		std::vector<Entry> ents;
		load_entries( pe , ents , nullptr );
		ents.erase( std::remove_if( ents.begin( ) , ents.end( ) ,
			[ & ] ( const Entry& e ) { return e.fp == cur.fp; } ) , ents.end( ) );
		ents.push_back( cur );
		std::sort( ents.begin( ) , ents.end( ) ,
			[]( const Entry& a , const Entry& b ) { return a.savedAt > b.savedAt; } );
		if ( ( int ) ents.size( ) > kCacheMaxBuilds )
			ents.resize( kCacheMaxBuilds );

		const std::string path = cache_path( );
		const std::string tmp = path + ".tmp";
		{
			std::ofstream f( tmp , std::ios::trunc );
			if ( !f )
			{
				mrv::logf( "AUTO" , "AVISO: nao escreveu %s" , tmp.c_str( ) );
				return;
			}
			f << "# marvel-esp auto-update offsets cache v3 (pattern scan + validacao viva)\n"
			  << "ver=" << kCacheVer << "\n";
			for ( const Entry& e : ents )
			{
				char buf [ 160 ];
				snprintf( buf , sizeof( buf ) , "entry=0x%016llX 0x%X 0x%X %llu %d %d %d %d\n" ,
					( unsigned long long ) e.fp , e.gworld , e.namepool ,
					( unsigned long long ) e.savedAt , e.asc , e.sets , e.hpCur , e.hpMax );
				f << buf;
			}
			f.flush( );
			if ( !f )
			{
				mrv::logf( "AUTO" , "AVISO: flush falhou em %s" , tmp.c_str( ) );
				return;
			}
		}
		if ( !MoveFileExA( tmp.c_str( ) , path.c_str( ) , MOVEFILE_REPLACE_EXISTING ) )
		{
			mrv::logf( "AUTO" , "AVISO: MoveFileEx falhou (%lu) — cache nao migrado" ,
				GetLastError( ) );
		}
	}

	// ---------------------------------- offsets de membros no cache do build atual
	// A cadeia de vida (actor->ASC->TArray de sets->par Health/Max) e resolvida
	// por medicao no vivo, que custa leituras. O fingerprint diz quando o build e
	// o mesmo: nesse caso os numeros medidos da ultima execucao valem e o boot
	// so os re-valida; build novo volta para a resolucao estrutural.
	inline bool get_members( int& asc , int& sets , int& cur , int& max )
	{
		const PeInfo& pe = seen_pe( );
		if ( !pe.fingerprint )
			return false;
		std::vector<Entry> ents;
		if ( !load_entries( pe , ents , nullptr ) )
			return false;
		for ( const Entry& e : ents )
		{
			if ( e.fp != pe.fingerprint )
				continue;
			if ( e.asc < 0 || e.sets < 0 || e.hpCur < 0 || e.hpMax < 0 )
				return false;          // cache v1/v2: sem membros
			asc = e.asc; sets = e.sets; cur = e.hpCur; max = e.hpMax;
			return true;
		}
		return false;
	}

	inline void put_members( int asc , int sets , int cur , int max )
	{
		const PeInfo& pe = seen_pe( );
		if ( !pe.fingerprint )
			return;
		std::vector<Entry> ents;
		load_entries( pe , ents , nullptr );
		Entry alvo;
		bool achou = false;
		for ( const Entry& e : ents )
			if ( e.fp == pe.fingerprint ) { alvo = e; achou = true; break; }
		if ( !achou )
		{
			alvo.fp = pe.fingerprint;
			alvo.gworld = ( std::uint32_t ) Off::GWorld;
			alvo.namepool = ( std::uint32_t ) Off::NamePool;
		}
		if ( !alvo.gworld || !alvo.namepool )
			return;                    // entrada sem os RVAs nao passa no filtro de leitura
		alvo.asc = asc; alvo.sets = sets; alvo.hpCur = cur; alvo.hpMax = max;
		alvo.savedAt = ( std::uint64_t ) std::time( nullptr );
		save_cache( pe , alvo );
		mrv::logf( "AUTO" , "cache: membros do fp 0x%016llX gravados (asc=0x%X sets=0x%X health=0x%X max=0x%X)" ,
			( unsigned long long ) pe.fingerprint , asc , sets , cur , max );
	}

	// --------------------------------------------- memo de scan (retry barato)
	// Candidatos desta instancia: se a validacao falhar porque o mundo ainda
	// nao subiu, o proximo resolve() revalida sem pagar outro scan de 20-40 s.
	struct Memo
	{
		std::uint64_t fp = 0;
		bool have = false;
		std::vector<Cand> cands;
	};
	inline Memo& memo( )
	{
		static Memo m;
		return m;
	}

	// ------------------------------------------------------- orquestracao
	// Valida o par (gw,np) ao vivo e so entao aplica em Off::. fonte so loga.
	inline bool try_apply( std::uintptr_t base , const PeInfo& pe ,
		std::uint32_t gw , std::uint32_t np , const char* fonte , bool salvar )
	{
		if ( !gw || !np || gw == np || !in_data_range( pe , gw ) || !in_data_range( pe , np ) )
		{
			mrv::logf( "AUTO" , "par 0x%X/0x%X rejeitado (fora de .data) fonte=%s" , gw , np , fonte );
			return false;
		}
		const WorldChk w = check_world_chain( base , gw );
		if ( !w.ok )
		{
			mrv::logf( "AUTO" , "GWorld 0x%X invalido (%s) fonte=%s" , gw , w.fail , fonte );
			return false;
		}
		if ( !validate_namepool( base , np ) )
		{
			mrv::logf( "AUTO" , "NamePool 0x%X invalido (decode) fonte=%s" , np , fonte );
			return false;
		}
		Off::GWorld = gw;
		Off::NamePool = np;
		Off::GNames = np;
		if ( salvar )
		{
			Entry e;
			e.fp = pe.fingerprint;
			e.savedAt = ( std::uint64_t ) std::time( nullptr );
			e.gworld = gw;
			e.namepool = np;
			save_cache( pe , e );
		}
		mrv::logf( "AUTO" , "OK: GWorld=0x%X NamePool=0x%X (fonte=%s)" , gw , np , fonte );
		return true;
	}

	// Retorna true se Off::GWorld e Off::NamePool estao validos ao vivo.
	// Ordem das fontes: cache -> memo (scan ja feito nesta instancia) -> scan.
	inline bool resolve( std::uintptr_t base )
	{
		const ULONGLONG t0 = GetTickCount64( );
		PeInfo pe;
		std::string path;
		if ( !locate_game_exe( path ) || !read_pe( path , pe ) )
		{
			mrv::logf( "AUTO" , "FAIL: nao li o PE do jogo (path=%s) — mantendo RVAs atuais" ,
				path.empty( ) ? "?" : path.c_str( ) );
			return false;
		}
		seen_fp() = pe.fingerprint;
		seen_pe() = pe;
		// log de cabecalho so quando o build muda (retries nao poluem)
		static std::uint64_t s_loggedFp = 0;
		if ( pe.fingerprint != s_loggedFp )
		{
			s_loggedFp = pe.fingerprint;
			mrv::logf( "AUTO" , "exe=%s" , pe.path.c_str( ) );
			mrv::logf( "AUTO" , "build: timestamp=0x%08X checksum=0x%08X image=0x%X fp=0x%016llX" ,
				pe.timeDateStamp , pe.checkSum , pe.sizeOfImage ,
				( unsigned long long ) pe.fingerprint );
		}

		// ---- fonte 1: cache (fp correspondente, ja validado em faixa) ----
		std::vector<Entry> ents;
		bool legacy = false;
		const bool haveEnts = load_entries( pe , ents , &legacy );
		if ( haveEnts )
		{
			bool achou = false;
			for ( const Entry& e : ents )
			{
				if ( e.fp != pe.fingerprint )
					continue;
				achou = true;
				if ( try_apply( base , pe , e.gworld , e.namepool , "cache" , false ) )
				{
					if ( legacy )
					{
						save_cache( pe , e );
						mrv::logf( "AUTO" , "cache v1 migrado para v2" );
					}
					return true;
				}
				break;
			}
			if ( !achou )
				mrv::logf( "AUTO" , "cache com %d build(s) mas nenhum do fp 0x%016llX" ,
					( int ) ents.size( ) , ( unsigned long long ) pe.fingerprint );
		}
		else
			mrv::logf( "AUTO" , "sem cache utilizavel — testando offsets embutidos antes do scan" );

		// ---- fonte 1b: offsets embutidos do header (rapido em build novo ja mapeado) ----
		if ( Off::GWorld && Off::NamePool &&
			 try_apply( base , pe , ( std::uint32_t ) Off::GWorld , ( std::uint32_t ) Off::NamePool , "builtin" , true ) )
		{
			return true;
		}

		// ---- fonte 2/3: memo desta instancia ou pattern scan novo ----
		std::vector<Cand>* cands = nullptr;
		if ( memo( ).have && memo( ).fp == pe.fingerprint && !memo( ).cands.empty( ) )
		{
			mrv::logf( "AUTO" , "reusando candidatos do scan em memoria (%u) — sem rescan" ,
				( unsigned ) memo( ).cands.size( ) );
			cands = &memo( ).cands;
		}
		else
		{
			long long ms = 0;
			if ( !scan_globals( pe , memo( ).cands , &ms ) )
			{
				mrv::logf( "AUTO" , "FAIL: pattern scan sem candidatos" );
				return false;
			}
			memo( ).fp = pe.fingerprint;
			memo( ).have = true;
			mrv::logf( "AUTO" , "pattern scan: %u globais distintas em %lld ms (top: 0x%X refs=%u)" ,
				( unsigned ) memo( ).cands.size( ) , ms ,
				memo( ).cands [ 0 ].rva , memo( ).cands [ 0 ].refs );
			cands = &memo( ).cands;
		}

		// ---- GWorld: valida a cadeia em ordem de refs ----
		WorldChk best;
		std::uint32_t bestRva = 0;
		unsigned tries = 0 , ptrOk = 0 , fails [ ] = { 0, 0, 0, 0, 0, 0, 0 };
		const char* failNames [ ] = { "-" , "world-ptr" , "persistent-level" , "game-instance" , "local-players" ,
			"local-player-ptr" , "player-controller" };
		auto failIdx = [ & ] ( const char* s ) -> int
		{
			for ( int i = 1; i < 7; ++i )
				if ( !strcmp( failNames [ i ] , s ) )
					return i;
			return 0;
		};
		for ( const Cand& cd : *cands )
		{
			// GWorld e um ponteiro lido com mov; os lea (vtables, strings, objetos
			// inline) nunca sao o GWorld e custariam leituras a toa.
			if ( !cd.movRefs )
				continue;
			std::uintptr_t probe = 0;
			if ( !mrv::comm::try_read<std::uintptr_t>( base + cd.rva , probe ) ||
				 !mrv::comm::is_valid( probe ) )
				continue;
			++ptrOk;
			const WorldChk w = check_world_chain( base , cd.rva );
			++tries;
			if ( w.ok )
			{
				best = w;
				bestRva = cd.rva;
				mrv::logf( "AUTO" , "GWorld candidato OK: RVA 0x%X refs=%u world=0x%llX" ,
					cd.rva , cd.refs , ( unsigned long long ) w.world );
				break;
			}
			else
				++fails [ failIdx( w.fail ) ];
		}
		if ( !best.ok )
		{
			mrv::logf( "AUTO" , "FAIL: GWorld nao validou em %u tentativas (%u slots com ponteiro). " \
				"etapas: world=%u gi=%u lp=%u lpptr=%u pc=%u" , tries , ptrOk ,
				fails [ 1 ] , fails [ 2 ] , fails [ 3 ] , fails [ 4 ] , fails [ 5 ] );
			return false;
		}

		// ---- NamePool: ranking do scan primeiro, depois caminhada de .data ----
		// Cada rejeicao custa 1 leitura (o gate de cabeca dentro de
		// validate_namepool), entao a lista inteira e barata ate ~60 s. O teto
		// antigo de 600 candidatos fazia o pool cair na caminhada de .data.
		std::uint32_t np = 0;
		unsigned npTries = 0 , npBudget = 0;
		const ULONGLONG npT0 = GetTickCount64( );
		for ( const Cand& cd : *cands )
		{
			++npTries;
			if ( validate_namepool( base , cd.rva ) )
			{
				np = cd.rva;
				break;
			}
			if ( ( ++npBudget % 256u ) == 0u &&
				 GetTickCount64( ) - npT0 > 60000ull )
				break;
		}
		mrv::logf( "AUTO" , "namepool: %u candidatos do scan testados em %llu ms%s" ,
			npTries , ( unsigned long long ) ( GetTickCount64( ) - npT0 ) ,
			np ? "" : " — sem match" );
		if ( !np )
		{
			mrv::logf( "AUTO" , "namepool nao estava entre os %u candidatos do scan — caminhando .data" ,
				npTries );
			if ( !namepool_walk_data( base , pe , np ) )
			{
				mrv::logf( "AUTO" , "FAIL: NamePool nao validou (decode None/ByteProperty/IntProperty)" );
				return false;
			}
		}

		const bool ok = try_apply( base , pe , bestRva , np , "scan" , true );
		if ( ok )
			mrv::logf( "AUTO" , "cache gravado em %s (%llu ms total)" ,
				cache_path( ).c_str( ) , ( unsigned long long ) ( GetTickCount64( ) - t0 ) );
		return ok;
	}

	// Checagem barata para o watchdog/probe: cadeia + decode, ~7 reads.
	inline bool quick_valid( )
	{
		const std::uintptr_t base = mrv::comm::base_address;
		if ( !base )
			return false;
		return check_world_chain( base , Off::GWorld ).ok &&
			validate_namepool( base , Off::NamePool );
	}

	// ---------------------------------------------------------- watchdog
	// Estado unico (ReaderThread chama tick; heal roda em thread separada para
	// o scan de 20-40 s nao congelar o overlay).
	struct Wd
	{
		ULONGLONG lastCheck = 0, deadSince = 0, lastRescan = 0;
		std::atomic<bool> running{ false };
	};
	inline Wd& wd_state( )
	{
		static Wd s;
		return s;
	}

	inline void watchdog_tick( )
	{
		Wd& s = wd_state( );
		if ( s.running.load( ) )
			return;
		const ULONGLONG now = GetTickCount64( );
		if ( now - s.lastCheck < 30000 )
			return;
		s.lastCheck = now;
		if ( !mrv::comm::base_address || mrv::comm::process_id <= 0 )
			return;

		const WorldChk w = check_world_chain( mrv::comm::base_address , Off::GWorld );
		const bool npOk = validate_namepool( mrv::comm::base_address , Off::NamePool );
		if ( w.ok && npOk )
		{
			if ( s.deadSince )
				mrv::logf( "AUTO" , "watchdog: offsets voltaram ao normal (transitorio)" );
			s.deadSince = 0;
			return;
		}
		if ( !s.deadSince )
		{
			s.deadSince = now;
			mrv::logf( "AUTO" , "watchdog: cadeia INVALIDA (world=%s pool=%s) — janela 90 s" ,
				w.ok ? "ok" : w.fail , npOk ? "ok" : "morto" );
			return;
		}
		if ( now - s.deadSince < 90000 )
			return;                        // transitorio de mapa/loading dura segundos
		if ( now - s.lastRescan < 600000 )
			return;                        // cooldown 10 min entre rescan forcados
		s.lastRescan = now;
		s.deadSince = 0;
		s.running.store( true );
		mrv::logf( "AUTO" , "watchdog: morto >90 s — re-resolvendo em background" );
		std::thread( [ ]
		{
			const bool ok = resolve( mrv::comm::base_address );
			if ( ok )
				mrv::logf( "AUTO" , "watchdog: curado — GWorld=0x%X NamePool=0x%X" ,
					Off::GWorld , Off::NamePool );
			else
				mrv::logf( "AUTO" , "watchdog: resolve falhou — proxima tentativa em 10 min" );
			wd_state( ).running.store( false );
		} ).detach( );
	}

	// Relatorio unico de offsets vivos (chamar depois do resolve). Mostra a
	// cadeia critica com o valor lido em cada etapa.
	inline void report( )
	{
		const std::uintptr_t base = mrv::comm::base_address;
		auto row = [ & ] ( const char* name , std::uintptr_t rva , std::uintptr_t v ,
			bool cond , const char* extra )
		{
			char line [ 224 ];
			snprintf( line , sizeof( line ) , "  %-26s +0x%-6llX = 0x%llX  %s%s%s" ,
				name , ( unsigned long long ) rva , ( unsigned long long ) v ,
				cond ? "ALIVE" : "DEAD" ,
				*extra ? "  " : "" , extra );
			mrv::logf( "AUTO" , "%s" , line );
		};

		mrv::logf( "AUTO" , "--- relatorio de offsets vivos ---" );
		std::uintptr_t world = 0;
		const bool wOk = mrv::comm::try_read<std::uintptr_t>( base + Off::GWorld , world ) &&
			mrv::comm::is_valid( world );
		row( "GWorld" , Off::GWorld , world , wOk , "" );
		if ( !wOk )
		{
			mrv::logf( "AUTO" , "  (sem world nao da pra checar o resto da cadeia)" );
			return;
		}
		std::uintptr_t v = 0;
		mrv::comm::try_read<std::uintptr_t>( world + Off::PersistentLevel , v );
		row( "UWorld::PersistentLevel" , Off::PersistentLevel , v , mrv::comm::is_valid( v ) , "" );

		std::uintptr_t lvArr = 0;
		std::int32_t lvCnt = -1;
		mrv::comm::try_read<std::uintptr_t>( world + Off::Levels , lvArr );
		mrv::comm::try_read<std::int32_t>( world + Off::Levels + 8 , lvCnt );
		{
			char ex [ 48 ];
			snprintf( ex , sizeof( ex ) , "(count=%d)" , lvCnt );
			row( "UWorld::Levels" , Off::Levels , lvArr ,
				mrv::comm::is_valid( lvArr ) && lvCnt > 0 , ex );
		}
		mrv::comm::try_read<std::uintptr_t>( world + Off::GameState , v );
		row( "UWorld::GameState" , Off::GameState , v ,
			v == 0 || mrv::comm::is_valid( v ) , v == 0 ? "(nulo — menu?)" : "" );

		const WorldChk w = check_world_chain( base , Off::GWorld );
		row( "UWorld::OwningGameInstance" , Off::OwningGameInstance , w.gi ,
			mrv::comm::is_valid( w.gi ) , "" );
		{
			char ex [ 48 ];
			snprintf( ex , sizeof( ex ) , "(cnt=%d)" , w.lpCnt );
			row( "GameInstance::LocalPlayers" , Off::LocalPlayers , w.lp ,
				mrv::comm::is_valid( w.lp ) && w.lpCnt > 0 , ex );
		}
		row( "ULocalPlayer::PlayerController" , Off::PlayerController , w.pc ,
			mrv::comm::is_valid( w.pc ) , w.ok ? "" : w.fail );

		const bool npOk = validate_namepool( base , Off::NamePool );
		row( "FNamePool (GNames)" , Off::NamePool , base + Off::NamePool , npOk ,
			npOk ? "(None/ByteProperty/IntProperty ok)" : "(decode falhou)" );

		mrv::logf( "AUTO" , "obs: offsets de classe (psArray/mesh/root/ossos) sao" \
			" resolvidos em runtime — veja a linha 'ciclo:' (raiz/comps/cst)" );
		mrv::logf( "AUTO" , "obs: watchdog revalida a cada 30 s (re-scan se morto >90 s," \
			" cooldown 10 min); cache guarda %d builds" , kCacheMaxBuilds );
		mrv::logf( "AUTO" , "--- fim do relatorio ---" );
	}
}
