# M15 — Broadband Managed IPTV Receiver: Protected Rewind

Course project "Software in Digital Television", group VII, task M15 (Linux + Web variant). A Web application in Chromium (kiosk mode) is the user interface of a managed IPTV receiver; it talks to a native C++17 DTV middleware over a WebSocket and plays the middleware's HLS output with hls.js. The middleware requests MPEG-TS over RTP from the team's head-end, parses PAT/PMT, detects protection, decrypts protected services with the key typed by the viewer (AES-128-CBC), rejects an incorrect key and packages the decrypted stream as HLS. Service list and EPG come from the team's OTT MW REST server; the archive is a server-side catch-up on a looped 10-minute file, so a protected program can be played again from a selected time in the past. The specification is [`SPECIFICATION.md`](SPECIFICATION.md).

## Team and work packages

| Member | Work package | Layer | Branch | Directories |
|---|---|---|---|---|
| Ivan Berenić | WP-AL | AL — DTV middleware (`dtvcore`, `dtv-middleware`) | `al` | `middleware/core/`, `middleware/main/` |
| Lazar Zubović | WP-PAL | PAL (DTV SDK and platform services), HAL, operator side except SRV-PKG | `pal` | `middleware/pal/`, `middleware/hal/`, `server/` (except `server/package/`), `content/` |
| Smilja Krulj | WP-APP | Application (Web UI) and the packaging tool SRV-PKG | `app` | `webui/`, `server/package/` |

Shared files are changed only on `main`, through pull requests: `SPECIFICATION.md`, `middleware/include/pal/` (IF-INT-04), `middleware/CMakeLists.txt`, `third_party/`, `scripts/`, `README.md`, `.gitignore` and `tests/` (Section 2.2.7 of the specification).

## Repository layout

| Directory | Content |
|---|---|
| `middleware/include/pal/` | `platform.hpp` — DTV SDK and platform interfaces (IF-INT-04), frozen |
| `middleware/core/` | AL library `dtvcore` and its unit tests (`tests/`, fakes in `tests/fakes/`) |
| `middleware/main/` | `dtv-middleware` entry point and its configuration `middleware.json` |
| `middleware/pal/`, `middleware/hal/` | PAL and HAL libraries, their unit tests, test program `pal_dump` (`pal/tools/`) |
| `server/` | Operator side: `common/`, `headend/`, `mw/`, `package/`, unit tests in `tests/` |
| `webui/` | Web application (plain ES2020 modules), unit tests, mock middleware |
| `content/` | Content generator and content configuration; generated `.ts` files are not committed |
| `third_party/` | Reused third-party sources (below) |
| `scripts/` | `start.sh`, `stop.sh` |
| `tests/` | `tools/`, `integration/`, `acceptance/`, `evidence/` (Section 5 of the specification) |

## Prerequisites

Every developer machine and the demo laptop: Ubuntu 24.04 LTS with the versions of Section 2.2.8 of the specification.

```bash
sudo apt install build-essential cmake libssl-dev libgtest-dev python3 ffmpeg fonts-dejavu-core tcpdump xdotool curl nodejs
```

```bash
sudo snap install chromium
```

- On Ubuntu 24.04 Chromium is a snap (`chromium`); `nodejs` of Ubuntu is 18.19. A newer Node.js also works with the test command below.
- The demo laptop runs the "Ubuntu on Xorg" session: `xdotool` does not work reliably under Wayland.
- `fonts-dejavu-core` provides `/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf` for the burned-in text of the content.

**All in one step:** `scripts/install.sh` installs the packages above, builds Release, downloads and checks the films, generates and packages the content (the keys are typed on standard input) and runs `sha256sum -c content/SHA256SUMS`. With `--content-from DIR` it copies the reference set of E3 instead of generating it. It can be run again; finished steps are skipped.

```bash
scripts/install.sh
```

## Build and test

All commands run from the repository root.

```bash
cmake -S middleware -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
```

```bash
ctest --test-dir build --output-on-failure
```

```bash
node --test webui/tests/*.test.js
```

The executables are built into `build/bin/`: `dtv-middleware`, `pal_dump`, `headend`, `mw_server`, `package_ts`. `ctest` runs the native unit tests of the receiver and of the operator side (`dtvcore_tests`, `hal_tests`, `pal_tests`, `server_tests`).

On a fresh clone, generate and package the content (next section) before `ctest`. The tests that read the content files fail, never skip, while the files are missing (Section 5.3.1), and report "content missing".

## Content

The content files are generated on every machine and are not committed (about 262 MB each). Generate the clear content with `content/generate.sh` (WP-PAL) and package the protected content with `build/bin/package_ts --in <clear.ts> --out <enc.ts>`, which reads the key from standard input (WP-APP): `svc-3.enc.ts`, `svc-4.enc.ts` and `test/svc-4.altpid.enc.ts` (Section 4.7.3). `content/SHA256SUMS` identifies the reference set of the defense laptop (Section 5.2.1).

**Films.** The picture and sound of the four services come from four films of the Blender Foundation (Section 4.7.2, specification 1.8). They are not committed; download them once into a directory outside the repository (about 1.6 GB), for example `~/m15-films`. The parentheses keep the shell in the repository root:

```bash
(mkdir -p ~/m15-films && cd ~/m15-films && curl -fLO https://download.blender.org/peach/bigbuckbunny_movies/big_buck_bunny_720p_h264.mov.zip && curl -fLO https://download.blender.org/durian/movies/Sintel.2010.720p.mkv.zip && curl -fLO https://download.blender.org/demo/movies/ToS/tears_of_steel_720p.mov && curl -fLO https://download.blender.org/ED/elephantsdream-720-h264-st-aac.mov && unzip -o big_buck_bunny_720p_h264.mov.zip && unzip -o Sintel.2010.720p.mkv.zip)
```

`content/generate.sh` checks the SHA-256 of the four files it reads and stops if one differs:

| File | SHA-256 |
|---|---|
| `big_buck_bunny_720p_h264.mov` | `45c8bafeb9a53df7f491198d2e71529701bcf1cd51805782089fac1d32869f9b` |
| `Sintel.2010.720p.mkv` | `f12c070e295b38cfc94ebd61ac3357c3bac82d1015985f1e8da93a4c6496c46d` |
| `tears_of_steel_720p.mov` | `efa9062d9cdb7a338e40ad530dfdf234806743f29ae6a1a136b97ece4e588e8f` |
| `elephantsdream-720-h264-st-aac.mov` | `6fc295e0e92835316ec95929ccfc664b05ed2434f673e6f5e684f98f7558a547` |

The downloaded archives have the SHA-256 `b0c9ade80b086179feee41514929de583966eec87c703575d97f051f88b33b67` (`big_buck_bunny_720p_h264.mov.zip`) and `d252f898641b20f51c64206f31063e659c28b152a9d988936736d1b56e6e4db3` (`Sintel.2010.720p.mkv.zip`). A download that stops early can be resumed with `curl -fLO -C - <URL>`.

The films are © Blender Foundation, www.blender.org: Big Buck Bunny, Sintel and Tears of Steel under CC BY 3.0, Elephants Dream under CC BY 2.5.

Generation of the reference set and the test set: 7 clear files, about 6 minutes on 12 cores. Together with the 3 encrypted files they need about 2.5 GB.

```bash
content/generate.sh ~/m15-films
```

Packaging, after `content/generate.sh` and the build; each command asks for the key of the service (K3 for `svc-3`, K4 for both `svc-4` files, Section 5.2.2) without echo:

```bash
build/bin/package_ts --in content/svc-3.ts --out content/svc-3.enc.ts
```

```bash
build/bin/package_ts --in content/svc-4.ts --out content/svc-4.enc.ts
```

```bash
build/bin/package_ts --in content/test/svc-4.altpid.ts --out content/test/svc-4.altpid.enc.ts
```

**Checksums.** FFmpeg does not produce the same bytes on every run, so a new generation gives new checksums (Section 5.2.1). On the defense laptop, therefore, generate and package once, then write and commit the checksums:

```bash
sha256sum content/*.ts content/test/*.ts > content/SHA256SUMS
```

Before every acceptance run the files must match them (PRE-1, Section 5.5.1):

```bash
sha256sum -c content/SHA256SUMS
```

**Test data** — content files, checksums, the keys of the protected services, the incorrect key and the expected services and EPG — is documented in Section 5.2 of the specification (NFR-17); this file does not repeat it.

## Run

The whole system is started and stopped with `scripts/start.sh` and `scripts/stop.sh` (WP-APP, NFR-12):

```bash
scripts/start.sh
```

```bash
scripts/stop.sh
```

`start.sh` starts the OTT MW server, the head-end and the middleware in this order, checks after each one that it has opened its TCP port (taken from the configuration files), checks `GET /` of the Web application and then opens Chromium in kiosk mode with its own profile (`~/snap/chromium/common/m15-kiosk`). If a component fails, it names it, stops the components it has started and exits with code 1; it does not start at all while a Chromium of the kiosk profile from an earlier run is still running (run `scripts/stop.sh` first). Options: `--diag` opens the page with `?diag=1` and writes the standard error of Chromium to `logs/chromium.log` (Section 5.1.8); `--test-set` starts the OTT MW server and the head-end with `server/config.test.json`. The standard output of the processes goes to `logs/<component>.out`, their log lines to `logs/<component>.log`. `stop.sh` stops Chromium (the kiosk profile only; the signals are sent from inside the Chromium snap, whose AppArmor profile refuses signals from outside it, issue #52), the middleware (up to 3 s for its orderly stop with `POST /stop`), the head-end and the OTT MW server. It finds `dtv-middleware`, `headend` and `mw_server` by their process name, so it also stops such processes that were started by hand or from another working copy of the repository. In kiosk mode the terminal is reached with the Super key; `Alt+F4` closes the kiosk window.

The processes, each started from the repository root:

```bash
build/bin/mw_server --config server/config.json
```

```bash
build/bin/headend --config server/config.json
```

```bash
build/bin/dtv-middleware --config middleware/main/middleware.json
```

The test set of Section 5.2.1 is served by `mw_server` and `headend` started with `--config server/config.test.json`. The Web application is opened at `http://127.0.0.1:8090/`. Each work package adds its own run notes to this file through a pull request.

## Specification checks

`SPECIFICATION.md` is frozen at the version given in its first table: changes are made only on `main` with the agreement of the owners concerned and a new document version; only Section 5.9 (test results) changes without a new version. After a change of a test table or of Section 5.9.3:

```bash
python3 tests/tools/trace_check.py --check
```

`--check` exits with 1 if Section 5.7 (traceability) or Section 5.9.2 (summary of the results) differs from what the script generates, or if a requirement, user story, transition, error or buffer has no test; `--write` replaces both sections with the generated text.

## Third-party sources

Vendored unchanged in `third_party/` (reused code, not team code in the sense of rule R5 of the specification). OpenSSL, GoogleTest and the other tools come from the Ubuntu packages above.

| Component | Version | Files | Source | License | SHA-256 |
|---|---|---|---|---|---|
| nlohmann/json | 3.12.0 | `third_party/nlohmann/json.hpp` | `https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp` | MIT | `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63` |
| Mongoose | 7.23 | `third_party/mongoose/mongoose.c` | `https://raw.githubusercontent.com/cesanta/mongoose/7.23/mongoose.c` | GPLv2 | `651d514ee52761c26af774d74e91346bf150c915120d967ec4332a69ea1600f5` |
| Mongoose | 7.23 | `third_party/mongoose/mongoose.h` | `https://raw.githubusercontent.com/cesanta/mongoose/7.23/mongoose.h` | GPLv2 | `0ee23157099964b7ca1c7bf3e02b1b8250cbd7838a6938fed63726e720f70b0b` |

The Web application loads hls.js 1.7.4 from `https://cdn.jsdelivr.net/npm/hls.js@1.7.4/dist/hls.min.js` (HLR-21).
