# Online play design

Goal: two to four players on different PCs play the same Wii Party session over the internet, peer to peer, with no central game server and with the least room for cheating that a peer to peer design allows.

## What the engine does today

The audit of the engine found these sources of non-determinism, which decide the design:

- **Guest time comes from the host clock.** `time_base()` in `engine/src/core/runtime.cpp` is the host `steady_clock` scaled to the 60.75 MHz Wii time base, and its origin is the wall clock. The decrementer, every timeout of the game and `OSGetTime` follow it.
- **Video retraces follow the host clock.** `g_next_retrace` in `engine/src/core/interrupts.cpp` is a host time point, so the retrace interrupt reaches the guest at a different instruction in every run.
- **Other threads feed the guest at their own pace.** The GPU thread signals draw done, the DSP and audio threads raise their interrupts, and the emulated Bluetooth reports every 5 ms of host time (`engine/src/input/wiimote.cpp`). With `video.copy_wait = 0`, EFB copies reach guest memory when the GPU finishes them.
- **The guest reads state that differs between PCs.** The NAND save, the Miis, the console language and the real date (`wall_clock_ticks()`).
- **Floating point must match across builds.** The translated code uses floats; two machines only agree if the engine build is identical and the compiler never contracts or reorders operations.

Consequence: today two instances fed the same inputs do not stay identical, so no netcode can be added without first making the emulation deterministic.

## Options

1. **Lockstep with virtual time (recommended).** Every PC runs the whole game. Only inputs travel over the network (a few hundred bytes per second). A fixed input delay hides the latency. Guest time stops following the host clock and advances with a counter of guest work, and every external event (retrace, draw done, DSP, IPC, disc) is delivered at a fixed point of that counter. Each PC renders its own screen at full quality.
2. **Remote play (streaming).** The host runs the game and sends video and audio to the others, who send their buttons. No determinism work, and the clients cannot cheat, but the host needs 5 to 10 Mbit/s of upload per remote player, adds a video encoder and decoder, and the pointer feels the added latency.
3. **State sync of the board.** Hook the game logic (dice, turns) and send results. It breaks with every minigame and was already tried in a fork that does not work.

Option 1 is the one that scales and that detects cheating, and it needs the most work first.

## Determinism harness (stage 1)

`WP_DETERMINISTIC=1` turns on the virtual time mode: guest time, the video retrace, the DSP, the audio DMA, the emulated Bluetooth and the console clock follow a counter that the guest advances (5 microseconds per poll while it runs, a jump to the next retrace while it is idle, 200 nanoseconds per read of the time base), and the GPU runs on the same thread. `WP_DETERMINISTIC_TURBO=1` skips the real-time pacing, and `WP_DETERMINISM_EVERY=N` logs a hash of the 88 MB of guest memory (and of each megabyte of it) every N retraces. Nothing of this runs when the variable is not set.

Results, on one PC, with the same scripted input (title, menus, player count, Mii and difficulty selection, start of an Isla Aventura game and its first rules screen):

- Two runs of 410 seconds of virtual time (24,600 retraces) have identical memory at all 205 checkpoints, and the same final hash.
- Getting there needed three fixes besides the virtual clock: an idle guest jumps only to the next event (disc, timer or retrace) instead of the next frame; every read of the time base advances the clock a little, so a loop that waits for the time cannot hang; and the EFB copies stay on the GPU as textures and are not written to guest memory in this mode. The copies were the only source of difference found: the GPU rounds them differently from run to run, and they are exactly what would differ between two graphics cards. The cost is that a game that reads a captured picture back from memory (the photo minigames) does not work online.
- A second test goes through Minigames, Free play and four players to a minigame (Rolling Obstacles, module mg405) and its rules screens, repeating the cycle for about 3,900 seconds of virtual time: two parallel runs have identical memory at all 1,952 common checkpoints.
- The memory that the DSP writes by DMA (audio) is left out of the hash.

Per-frame inputs: in the deterministic mode the guest does not read the devices. At every retrace the engine latches one input sample per channel (buttons, pointer and accelerometer, quantized to 1/16384 for the pointer and 1/4096 for the accelerometer), applied two retraces later (`WP_INPUT_DELAY`), and the Wii Remote emulation reads only that latched sample. `WP_INPUT_RECORD` writes every latched frame with a header, the frame number and a checksum, and `WP_INPUT_REPLAY` plays it back and stops with an explicit message in the game log on a short file, a wrong frame number, a bad checksum or a different delay. Two checks passed on one PC on 2026-11-23: a scripted session recorded and replayed (17,203 frames, 573 memory samples identical), and a session played with the real mouse in real time (42 seconds of menu navigation, 2,519 frames, 12 button presses, 488 pointer changes) recorded at real-time pace and replayed at turbo speed, with identical memory at all 83 checkpoints and identical input hashes in all 2,519 frames. What they show: for those sessions, the live capture and the latch produce a stream that replays to the same game, and a real-time run and a turbo run agree. What they do not show: the motion that the mouse produces with a held key, held keys in general, gamepads, a minigame played with live input, or any other PC.

Open condition before any netcode is written: all of this is validated on one machine. The same scripted run, with the same build, must give the same hash log on a PC with another CPU and another graphics card, and on Linux. The graphics card should no longer matter for the state (the copies stay on the GPU), so the real risks are the processor's floating point (paired singles, estimates, the C library's math functions) and a build that is not bit-for-bit the same. Players who test the beta can produce the log with one command, so this is part of the beta and not a separate phase.

Tools for finding a divergence: `WP_DETERMINISM_EVERY=N` logs the hash and the hash of each megabyte; `WP_DETERMINISM_CHUNK=n` adds the hash of each 4 KB page of megabyte n; `WP_DETERMINISM_DUMP=p` writes the content of page p of that megabyte.

Not yet covered: a minigame, another GPU or CPU, and a Linux build.

## Transport v0 (development only)

`engine/src/net/netplay.cpp` is a first transport, enabled only in the deterministic mode with `WP_NET_ADDRS` (a comma separated list of `ip:port`, one per player, 2 to 4) and `WP_NET_SLOT` (the position of this instance in that list). It is not reachable from the launcher, the game menus or any release setting, and normal play does not use it.

- **What it does:** UDP, no extra library. A handshake that checks that every peer runs the same build fingerprint and input delay and waits until all peers have seen each other. Every peer sends only its own player's input, with the last unacknowledged frames repeated in each packet so lost packets are recovered, and a hash of the guest memory every 120 retraces that the others compare with theirs. A game that diverges or a peer that sends nothing for 30 seconds stops the process with a message in the log. Packets from an address that is not the configured peer's, with a wrong size or with a slot out of range are dropped.
- **What it does not do:** no NAT traversal, no signaling, no rooms or invite codes and no relay. The encryption is described in the next section.
- **Simulator:** `WP_NET_LOSS` (percent), `WP_NET_LATENCY_MS` and `WP_NET_JITTER_MS` delay or drop the packets this instance sends.

Checked on 2026-11-28, on one PC with two instances of the same build and the same scripted inputs (one script per player):

- On loopback with an input delay of 2 frames, the second instance started five seconds after the first: 16,440 retraces with identical memory at all 137 common checkpoints, 130 state hash agreements inside the protocol, and byte identical input records, in which player 2's input is present in every frame (40 button presses).
- With 60 ms of latency, 20 ms of jitter and 5 percent of packets lost in each direction, and an input delay of 8 frames: 9,240 retraces, 77 identical checkpoints and byte identical input records.
- The single player deterministic mode gives the same memory as before the transport was added (502 common checkpoints).

What this shows: the lockstep of inputs and the periodic hash check work between two instances and survive the simulated loss and delay. What it does not show: any behaviour on a real network, with another CPU or graphics card, with a live controller on the remote side, or between machines that differ in anything the guest can see. The two instances shared the same virtual NAND folder.

## Authenticated encryption (development)

The transport no longer sends anything in the clear except the 8 byte packet header. It uses Monocypher 4.0.2 (vendored in `third_party/monocypher`, BSD-2-Clause or CC0) because it is two files that build with the rest of the engine and need no extra download in the installer, while libsodium would have needed a prebuilt library for every platform.

- **Room secret:** the 32 bytes in `WP_NET_SECRET` (64 hexadecimal characters). Whoever holds it is a member of the room; a lobby has to distribute it, for example in the invitation. It is not written to any log.
- **Handshake:** each peer makes a fresh X25519 key pair and a random 16 byte value at start. Its HELLO packet carries both, the build fingerprint, the profile and a 16 byte BLAKE2b tag keyed with a key derived from the room secret. A HELLO that does not pass the tag is dropped, so a stranger cannot take part in the handshake or change the profile.
- **Keys:** for each pair of peers the key is a keyed BLAKE2b hash, with the room secret as key, of the two ephemeral public keys, the two random values, the two slots and the X25519 shared secret. It is different for each pair and each session, and an all zero shared secret is refused.
- **Packets:** inputs and state hashes travel in XChaCha20-Poly1305 with the header as authenticated data and a 64 bit counter per direction as the nonce. A packet that fails its tag, repeats a counter or is older than 64 counters is dropped. A peer whose address is not the configured one, or that sends more than 3,000 packets per second, is ignored. Keys cannot change after the match has started.
- **What this gives:** an outsider cannot read the inputs, inject or alter inputs or hashes, or replay old packets. "Signing" here is the packet tag: each packet is authenticated to the pair, which is enough for direct connections. Public key signatures would be needed to show a third party (a relay, a referee) who sent what, and are not used.
- **What it does not give:** a member of the room knows the room secret, so during the handshake a member could pose as another member to a third one; the hash check would then reveal the divergence, but not who caused it. Binding a player to a long term identity needs a signed list of players distributed by the lobby and is left for the lobby stage. The secret reaches the process as an environment variable, which other processes of the same user can read. Nothing is hidden from a peer about the game state itself (see the threat model).

Checked on 2026-11-28 on one PC with two instances:

- Known answer tests: the X25519 exchange of RFC 7748 section 6.1 and the BLAKE2b hash of "abc". Unit tests: a flipped bit in any byte of a packet is rejected, a wrong key, wrong sender or wrong header is rejected, a repeat is rejected, packets that arrive out of order inside the window are accepted and older ones are not.
- With the same secret, on loopback: 14,160 retraces and 118 identical checkpoints. With 60 ms of latency, 20 ms of jitter and 5 percent of packets lost: 6,240 retraces and 52 identical checkpoints.
- With different secrets the two instances never connect, never exchange state and drop each other's packets.
- With a proxy between them that flipped a bit in 10 percent of the input packets, duplicated 20 percent, re-sent an old packet 10 percent of the time and injected about 20 random datagrams per second (30,166 packets forwarded, 2,849 corrupted, 6,057 duplicated, 2,980 replayed and 1,386 of garbage): 17,880 retraces and 149 identical checkpoints, with no crash.

Not checked: a fuzzing run of the packet parser, timing side channels, a real network, a peer that deliberately plays the handshake out of order, and a second PC.

## Canonical profile (development)

Every input the guest can see must be the same on every peer, so an online session does not use the player's own save, Miis, settings or SRAM. Audit of what reaches the guest from the host: the language, the video mode (PAL60) and the aspect ratio flag of the SYSCONF file, the area code taken from the disc, the Mii database, the save, the SRAM, the real time clock and the disc files. The audit found one real problem, fixed here: the real time clock of the console added the PC's UTC offset even in the deterministic mode, so two PCs in different time zones would have diverged. The deterministic mode now uses an offset of zero.

When `WP_NET_ADDRS` is set, `engine/src/net/online_profile.cpp` builds the session before the guest starts:

- **A separate folder** `games/wiiparty/online/slotN` with its own NAND and SRAM, cleared at the start of each session only if it carries the marker file that the session writes; any other folder with that name makes the game stop without touching it. The real NAND, SRAM and `settings.ini` are never opened.
- **A shared match profile:** language (`WP_NET_LANGUAGE`, default `en`), PAL60 (`WP_NET_PAL60`, default on), widescreen on, no custom Miis (the game uses its own guests) and no save. For a launcher room, the host chooses the language and video mode for the match. The host’s console settings supply the defaults, with English used when the console language is automatic or unsupported.
- **A check in the handshake:** each peer sends the language, the video mode and a hash of the disc's `boot.bin` and `main.dol`, and refuses to play with a peer that differs, with a message that names the difference.

Checked on 2026-11-28 on one PC: two instances whose own settings conflicted on purpose (Spanish with PAL60 off, and French with PAL60 on) both ran the same profile (English, PAL60, same disc hash), reached the menu, and gave 15,600 retraces with 130 identical checkpoints. The real save, settings and SRAM files kept the same hashes. Two peers with different profile languages refused to play. A folder without the marker was left alone. Two single player runs with different `TZ` values gave identical memory at 137 checkpoints; this does not prove that the Windows C library applied the variable.

Limits: every player plays in the language of the room, because the language selects the game's own text files; custom Miis are not shared yet; a new save goes through the game's first start flow; the profile comes from environment variables and a lobby has to distribute it; a peer that stops because of a different profile does not tell the other one, which waits until the two minute timeout.

## Determinism check for testers (development)

Online play needs two different PCs to compute the same game state. The check lets a tester find out whether their PC does, without a second PC and without a shell.

- The launcher runs the installed game headless on a shipped recorded input session (`games/wiiparty/determinism/session1.wpin`, 30,360 frames, made with the canonical profile under a fresh NAND) in the canonical online profile (`WP_DETERMINISM_PROFILE`, session folder `games/wiiparty/online/check`, so the real save is never touched) with the virtual clock and a guest memory hash every 120 retraces.
- It compares the hashes with the shipped reference `ref-<disc id>.txt` (253 checkpoints for SUPP01) and reports `match`, `diverged at checkpoint N`, `no reference` (another disc, or disc files that differ from the reference) or `error` (crash, cancelled, timeout, another check running).
- From the System page of the launcher (button, progress, copyable report) or `--determinism-check` (exit code 0 match, 1 diverged, 2 error, 3 no reference). The report holds the build fingerprint, the disc profile hash, the checkpoints and the tail of the game log, with the install folder, the Windows profile folder and the user name replaced.
- The reference must be regenerated with `tools/determinism_reference.py` from the log of a checked replay whenever a change alters the guest-visible behavior; the session file only changes if the record format changes.
- Verified on the development PC (2026-11-28): match at 253 of 253 in about 76 seconds; a reference with one altered checkpoint is reported as diverged at that checkpoint with exit code 1; a missing reference gives exit code 3. Two checks started at once interfere through the shared log, so the runner refuses to start a second one within 15 seconds of the last log write.
- Limit: a match on one PC proves nothing about a different CPU. The point of the check is to collect results from other PCs (testers issue).

## Experimental LAN rooms

1. Install the same version of Wii Party Recomp and the same disc version on each PC. Turn on **Online play** in launcher **Settings** to show **Multiplayer**.
2. Under **Connection**, choose the IPv4 address reachable by the other players on the local network and set the port. The launcher remembers the network address, port and input delay. The host chooses the match language (English, German, French, Spanish, Italian or Dutch), 50 or 60 Hz, and an input delay of 2 to 8 frames (default 4). These choices apply to every player.
3. The host selects **Create room** and **Copy invitation**, and shares the invitation privately. It contains the host address, port and a random session credential, and expires when the room closes or starts, or after ten minutes.
4. Guests paste the invitation and select **Join**. The room turns away a guest whose launcher version differs from the host's. The host selects **Start match** once everyone has joined. Each PC runs its own copy with the host’s match settings and uses its own keyboard, mouse or configured controller. The match uses the separate online save and Mii data.

Allow launcher TCP on the host and game UDP on every player's chosen local port if the firewall asks. The default is 41271 for both protocols. Every player must be reachable by every other player on the advertised IPv4 endpoints. If testing two instances on one PC, use 127.0.0.1 and different local ports. The game logs each slot to `logs/lan-player-N.log`. Both logs should contain `all 2 players connected` and `state hash agrees` during a successful two-player smoke test. Start a new room after a disconnect.

The launcher uses TCP to distribute an authenticated roster, then passes it to the existing encrypted UDP lockstep runtime. It binds game traffic to the IPv4 address used by the lobby on that PC. The launcher starts room networking when a player creates or joins a room. The host advances each new connection separately and drops stalled handshakes after about three seconds. There is no central room directory or NAT traversal. The photo minigame readback limitation in deterministic mode still applies.

Windows loopback tests covered four lobby slots, the handoff of the host’s match settings, the expiration of a silent connection, and joining and starting while another connection was silent. Earlier tests ran two headless game processes on one PC, including simulated packet loss and latency. A short manual check between two Windows PCs over Hamachi created and joined a room and started the match on both PCs, which were closed again right away; the match was not played through and the logs were not inspected. Longer play over a mesh VPN, three or four PCs and four game processes remain untested. A manual windowed session on one Windows PC (2026-12-07, build of `dfcc465`) ran two game processes over loopback with the same handoff variables the room passes (four-frame delay, English, PAL60), each window controlled by hand: both logs show all 50 state hash checks agreeing up to frame 6000 (about 100 seconds, from the menus into module `mr001`) and both processes closed normally. The processes were started directly rather than through the launcher room, and no minigame was played.

## Invitation code

There is one format, in `engine/src/net/invite.cpp`, used by the launcher rooms and by the development transport. A code is `WPI1-` followed by 72 characters in groups of six; case does not matter and `O`, `I` and `L` are read as `0` and `1`. It holds a kind, an IPv4 address, a port, the match language, the 50 or 60 Hz choice and a 32-byte secret, plus a 4-byte check, so a mistyped or truncated code is refused before any connection is attempted.

The kind says what the code opens, and a code of the wrong kind is refused with a message that says where to use it:

- **Room** (launcher **Multiplayer** page): the address and port are the host's room, and the secret is the room credential from which the game secret of the match is derived. The language and the 50 or 60 Hz choice only repeat the host's settings; each game uses the roster that the host sends.
- **Direct** (`WP_NET_HOST` prints one and `WP_NET_INVITE` takes it): the address and port are the host's game UDP socket and the secret is the game secret. Two instances only, for development.

Codes from 0.1.30-alpha that start with `WP1-` are not accepted any more; they lived only as long as their room.

## Plan

1. **Determinism harness.** A virtual time mode (`WP_DETERMINISTIC`) and a per-second hash of guest memory in the log. Run the same scripted input twice and compare. Fix each divergence until the hashes match for ten minutes of play. This stage decides the real cost of the rest.
2. **Identical start.** A canonical online profile: fixed save, fixed Miis shared between players, fixed language and date, same disc hash and same engine build on every peer.
3. **Transport.** UDP with authenticated encryption, a short handshake, input exchange with a fixed delay, periodic state hash exchange, rooms joined by an invite code.
4. **Connection.** Direct connections with hole punching, a small signaling service to exchange addresses, and a relay only if direct connections fail too often.
5. **Interface.** Lobby in the launcher and the F10 menu, and Discord invitations through the Rich Presence party fields.

## Threat model

A peer to peer game cannot stop a player from modifying their own PC. The aim is to detect it, to keep it from hurting the others, and to avoid new ways in.

- **Tampered game state.** Every peer sends a hash of the guest state every second. A peer whose hash differs from the majority is removed and the match stops. A changed dice roll, score or position shows up as a divergence.
- **Forged inputs.** Each peer sends only the inputs of its own players, signed with the key of the session. Values are checked against the allowed range and rate.
- **Predictable random numbers.** With a shared deterministic state, a modified client could compute future dice. Mitigation: the seed of the random generator is renewed each round from entropy that all peers commit to and reveal.
- **Hidden information.** Every peer holds the full state, so information that the game hides (a secret choice in some minigames) can be read from memory by a modified client. This cannot be prevented in this design and will be listed as a known limit.
- **Attacks through the network.** Every packet is bounded in size, parsed with explicit checks, never trusted for lengths or indexes, rate limited, and fuzzed. No peer can make another run code or write files.
- **Privacy.** Peers see each other's IP address in a direct connection. The relay option hides it; the room code is random and short lived.
- **Saves.** An online match never reads or writes the player's real save.

## Product requirements

The recompilation stays a 1:1 copy of the game. Online play is an optional addition and is off until the player asks for it.

- **Off by default and invisible when off.** With `online.enabled = 0` there is no network code running, no virtual time mode, no deterministic scheduling and no extra button: the game behaves as it does today.
- **Choice at install.** The launcher asks, when the game is installed, whether to enable online multiplayer. The question explains in plain words what it does: the other players' PCs connect directly, they can see the player's IP address unless a relay is used, and the game of an online match does not touch the real save. The answer is stored in `games/wiiparty/settings.ini`.
- **Changeable later.** The same switch is on the launcher Settings page (and in the F10 menu), and the install question says so.
- **A button inside the game.** The planned fourth, green **Online** button sits next to the three buttons at the bottom of the main menu. When online is enabled, it opens its own menu (create or join a room, invitation code, players, leave). It is drawn by the engine over the game with the look of the game's own menus, and it is not part of the game's code. Patching the game's own menu to add a real button is possible later but is a much larger piece of reverse engineering.
- **A match never changes the offline game.** The canonical online profile is used for the match; the player's own save, Miis and settings are left alone.

## Decisions needed

- Lockstep with virtual time, or remote play.
- Whether a relay server is acceptable if direct connections are not enough (it costs money to run).
- A cryptography library (libsodium) for the handshake and the packets, because writing our own is the wrong place to save a dependency.
