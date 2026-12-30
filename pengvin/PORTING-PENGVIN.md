# Tenet-VI no PengVIn — o port (fase 1)

O rewind de 15 segundos do Wilnox23 como mod nativo Linux para o PengVIn, no padrão dos
ports da comunidade (`pengvin-community-mods`): o C++ upstream compila quase intacto contra
um `compat/` que traduz a API do ViceHook Windows e o Win32 para o HostApi do PengVIn.

- **Upstream:** https://github.com/Wilnox23/Tenet-VI (v0.8.7, GPL-3.0)
- **Porte:** `0.8.7-pengvin.1`, branch `pengvin-port`
- **Alvo:** o mesmo build que o upstream mira — `game_scarlett_master.exe` 1.0.2.1, PE
  timestamp 1794606036. Todo recurso com RVA auto-valida pela assinatura de bytes e se
  desliga sozinho se o build não bater.

## Como buildar

```sh
./pengvin/build.sh        # -> pengvin/build/libtenet_vi.so
```

GCC (c++17), sem Rust. As flags vêm do port do kerosene (`-maccumulate-outgoing-args` para
as chamadas Win64, `-fno-gnu-unique`). O build Windows upstream continua funcionando: as
edições nos fontes são todas guardadas (`PV_WIN64` vazio no MSVC, `PV_TRY` mapeado de volta
para `__try` no SDK).

## Como instalar e testar

```sh
mkdir -p ~/.local/share/PengVIn/mods/tenet-vi
cp pengvin/mod.toml pengvin/build/libtenet_vi.so ~/.local/share/PengVIn/mods/tenet-vi/
# habilite na página Mods do launcher (ou em mods/.pengvin/state.toml: tenet-vi = true)
```

O log fica em `mods/.pengvin/logs/tenet-vi.log`. No jogo: **LB + RB juntos** (ou Page Down)
e solte — o mundo volta de onde você soltar.

## Arquitetura

| Peça | O que faz |
|---|---|
| `pengvin/include/windows.h` | Win32: tipos, VK codes, `EXCEPTION_*`, `PV_TRY`/`PV_EXCEPT` (o padrão do kerosene: `sigsetjmp` + roteador SIGSEGV/SIGBUS em frente ao do PengVIn), `AddVectoredExceptionHandler` (fixups de fault do título, ex. o do cloth-in-zone do world.cpp), `GetModuleFileNameW`/`GetFileAttributesW`/`_wfopen_s`, `PV_WIN64` (`__attribute__((ms_abi))`) |
| `pengvin/include/main.h` | A sub-API do ViceHook que o Tenet chama, declarada para Linux |
| `pengvin/src/entry.cpp` | `pengvin_mod_entry`: valida a ABI (1.6 — cadeia compartilhada de detours), instala o fault guard, registra os callbacks e chama o `DllMain(DLL_PROCESS_ATTACH)` upstream **sem edição** |
| `pengvin/src/vh_shim.cpp` | A API do ViceHook sobre o HostApi: fibras, natives por id, **hooks pela cadeia compartilhada de detours (`host->detours`, ABI 1.6 — "the newest runs first, and its original calls the one before it"; a API antiga `install_detour` é exclusiva e se recusa em qualquer vizinho, os docs mandam usá-la só em ABI ≤1.5)**, pad merged (bits GameInput → layout XINPUT que o Tenet espera), draw normalizado na overlay, `title_timestamp` como `getGameVersion`. Hooks recusados logam o código exato: 2 = bytes patcheados por outro mod, 6 = função taken |
| `pengvin/src/fibers.cpp` | Agendador de fibras ucontext (1 MiB + guard page, máx. 32): os 10 scripts do plugin (scriptMain, ghosts, 4×cars, 4×drivers) |
| `pengvin/src/fault_guard.cpp` | O roteador de faults + os fixups VEH + `PvTebScope` (publica os limites da stack da fibra no TEB do título, sem o que um `__chkstk` de frame grande faulta na guard page — o kerosene documenta exatamente esse crash) |
| `pengvin/src/effect_stub.cpp` | Fase 1 sem o efeito visual (abaixo) |
| `pengvin/include/intrin.h` | `YieldProcessor`/`_ReturnAddress` do audio.cpp |

### ABI Win64 (`PV_WIN64`)

O título chama código com a convenção Win64. No GCC isso é `__attribute__((ms_abi))`; o
porte marca com `PV_WIN64`: as 23 funções detour instaladas via `hookInstall`, os 22 typedefs
de ponteiro para função do título, os casts inline `reinterpret_cast<...>(g_game + RVA)` e os
`at<F>(rva)` do clothes.cpp. O build Windows vê o macro vazio (o default do MSVC x64 já é
Win64). Verificado no desmontagem: detours leem `rcx/rdx/r8/r9`, chamadas diretas cargam
`rcx`.

### `__try`/`__except`

Os 57 blocos SEH do upstream (todos com filtro `EXCEPTION_EXECUTE_HANDLER`) viraram
`PV_TRY`/`PV_EXCEPT` — renomeados porque o libstdc++ define `__try`/`__catch` próprios. No
Linux viram `sigsetjmp` + o roteador de faults; no Windows, o SDK mapeia de volta para
`__try`/`__except`. O fault do cloth-in-zone do world.cpp (`AddVectoredExceptionHandler`)
funciona pelo mesmo roteador: o fixup reescreve o quadro de registradores e o título retoma
no RIP novo.

## O que funciona na fase 1 / o que ficou de fora

| Recurso (README upstream) | Estado no port |
|---|---|
| Você, pessoas e veículos: lugares, velocidades, animações, roupas, rodas | ✅ animações/roupas verificadas em jogo com todos os mods ligados (poses + clothes); ⚠️ rodas: hook `0x4E2A0D0` recusado (code 2, patcheado por outro mod) |
| Mortes, quedas, ferimentos, veículos danificados | ✅ |
| Trânsito que o jogo removeu: refeito | ✅ **fase 2a** — create-and-wait implementado: token de tipo do script (Task<T>, walk de frames → programa v111 → type table) → `VI_CREATE_*_ASYNC` com as células exatas do ViceHook (disasm) / pandamart → pin da task à script thread (`title+0x381a110`) → poll do status (`+0x12`: 5/6/7 terminal) → entity (`+0x28`/`+0x30`) → `DOES_ENTITY_EXIST` → unpin (`title+0x205d410`); ~300 polls de 16 ms. Toda falha degrada p/ FALSE com uma linha de log da razão (token não achado / recusa / pin / timeout / fora de fibra). Aguardando teste em jogo. |
| Explosões, fogo, fumaça, marcas no chão | ⚠️ hooks recusados por mecanismo (code 3 — ver abaixo); marcas/objetos via timeline ✅ |
| Grenades, sticky bombs, foguetes, balas e munição | ✅ (hook de balas do world.cpp + trails na overlay) |
| Objetos quebrados ou movidos | ✅ (hooks de pose/jobs) |
| Polícia: estrelas e o que sabem de você | ✅ (hooks de stats) |
| Som, tocado ao contrário | ✅ se o hook de `kCopyChannel` instalar (auto-validação) |
| Perfis criminais e relacionamentos | ❌ `gameFieldGet/Set` não existem no port — o upstream também marca como "does not work yet" |
| Rewind depois de morrer | ❌ (upstream também: "Not done") |
| Efeito visual sandevistan/básico | ❌ **fase 1 = `effect = none`**: o effect.cpp desenha via D3D12 cru (vtables de command queue), que o PengVIn traduz para Vulkan e um mod não alcança (o `pengvin-mod audit` diz o mesmo). O rewind em si não depende dele; o contador `<< -X.X s` e a barra de progresso continuam na overlay. Fase 3 reimplementa via overlay/present. |
| **Coexistência com vise/Heavy Weight** | ✅ **verificada em jogo (2026-12-30, todos os mods ligados)**: os dois hookam a pose pass (`0x4DA5740`), mas a cadeia compartilhada de detours (ABI 1.6) encadeia — `Bones on`, `70–83 with bones`, `poses 2632+ de 36164`. A primeira tentativa usou a API exclusiva `install_detour`, que recusa vizinhos e misreportava a razão como "bytes did not match" — o dump do jogo foi verificado byte a byte (10/10 RVAs limpos) e a culpa era da API, não de conflito. |
| Hooks recusados por **mecanismo** (code 3, `HOOK_UNSUPPORTED`: "the first instructions cannot be moved") | ✅ **3 recuperados via entry hooks (`stage_entry`, fase 2b)**: debris (`0x50225D0`), stand-in fade (`0xA9A070` — corrige o "cars made again will be see-through") e speakers/sound guard (`0x1B330`) — os três são wrappers puros (sempre chamam o original; gravam/ajustam argumentos), então `before`/`after` com registradores dizem a mesma coisa. ❌ **4 continuam off**: smoke (`0x4EBD500`), explosions (`0xF03270`) e fire check (`0x1FD4C30`) **suprimem o original durante o rewind** — entry hook não suprime a função (skip só existe no `stage_call` em call sites); precisam de um motor de detour manual que mova instruções inteiras (fase futura ou pergunta à comunidade). Pose job (`0x48AB3F0`) e post-pass (`0x4EECDC0`) são opcionais e acoplados ao estado interno de poses — pouco ganho sobre a pose pass que já funciona. |
| Hook recusado por **conflito** (code 2, `HOOK_BYTES_DIFFER`) | ❌ rodas (`0x4E2A0D0` kWheels): patcheada por outro mod (identidade desconhecida — ninguém nos logs reivindica). Feature menor (estado das rodas no rewind). |
| `holdGamePad` (bloquear pad durante o rewind) | ⚠️ os bits de botão são consumidos via `on_gamepad`; os pseudo-bits `VH_PADMASK_*` (gatilhos/sticks) ainda não são aplicáveis — loga uma vez |
| `poolCapacity`/`worldGetAll` | ❌ só diagnosticamente/log; o caminho primário do Tenet (`world::around`, leitor próprio de pools com auto-validação) é que conta |

## Créditos e licenças

- **Tenet-VI** — Wilnox23, GPL-3.0. O port mantém a licença; o `LICENSE` upstream vale.
- **Padrão PV_TRY / swap_teb_stack / build flags** — o port do kerosene
  (`pengvin-community-mods`, GPL-3.0-or-later), citado no código.
- **`pengvin_mod.h`** — pengvin-sdk (MIT-0), cópia pinada em `pengvin/include/`.
- **Natives** — GTA VI NativeDB via ScriptHook VI (CC-BY 4.0), nos headers do próprio
  upstream (`SDK/inc/natives.h`); os ids batem um a um com a SDK nativa do ViceHook
  PengVIn (mesmo NativeDB, mesmo build 1.0.2.1).
- **SDK do ViceHook** — 0x000NULL, os headers do upstream (`SDK/inc/`).

## Roadmap

- **Fase 2:** spawn (create-and-wait sobre as natives async ou RVAs de pool do título),
  `gameField` (relationship/heat), `poolCapacity`/`worldGetAll` próprios, `VH_PADMASK_*`.
- **Fase 3:** o efeito visual via overlay/present do host (ou D3D12 traduzido, se o host
  expor as filas — hoje não expõe).
- **Fase 4 (opcional):** submissão ao `pengvin-community-mods` (o guia pede post no Fluxer
  `#mod-port-requests` antes; GPL-3.0 permite o port com crédito).