# Emberlog

Self-hosted log search and error-spike alerts. A C++20 engine stores and searches the logs; a Next.js app shows what is going wrong, and where.

**Live demo:** https://emberlog-eshani.vercel.app (runs on a free host, so it can take about a minute to wake)

![Overview while a service is failing](docs/overview.png)

The big panel is grey while everything is healthy and turns vermilion when an alert fires.

## Start it

```sh
docker compose up
```

Open http://localhost:3000, choose **Open the demo**, then press **Break it**. About 15 seconds later the panel turns, an incident opens, and it shows the first bad line. To use alert rules, tokens and webhooks, set up the admin account from the same sign-in page.

`DEMO=0 docker compose up` starts it empty, for your own logs.

## Send logs

| Source | How |
| --- | --- |
| HTTP | Create a token in Settings, then `curl localhost:7700/ingest -H "Authorization: Bearer $TOKEN" --data-binary @app.log`. One line per event, up to 16 MB a request. A 429 means retry in a second. |
| A file, followed as it grows | Put it in `./logs` and set `TAIL=/logs/app.log=my-app` in `.env`. Rotation and truncation are handled. |
| Docker containers | `docker compose -f docker-compose.yml -f docker-compose.docker-logs.yml up`. This mounts the Docker socket, which is equal to root on the machine. |
| Bulk import, offline | `emberlog import DIR FILE...` with the engine stopped. |

JSON and logfmt are parsed. Anything else is kept as raw text, counted, and still searchable. Recognised names: `ts`/`time`/`timestamp`, `level`/`severity`, `service`/`app`, `trace_id`, `msg`/`message`.

## Search

| Type | Finds |
| --- | --- |
| `service:payments level:ERROR,WARN` | Field values. A comma means "or"; `pay*` matches a prefix |
| `ERR_TIMEOUT` | A whole word. Uses the token index |
| `"timed out after"` | Any part of a line |
| `/order 12\d+/i` | A regular expression. RE2 runs in linear time, so no pattern can hang the engine |
| `-service:gateway` | Everything except |

Searches are case-sensitive, except regular expressions ending in `i`. Press `Ctrl/⌘ K` for commands, `/` to search, `j` and `k` to move through lines.

## How it works

```
files, HTTP, Docker, demo ─► ring buffer ─► parser ─► 64 MB segments on disk
                                                │              │ mmap
                                    live tail ◄─┼─► detector   └─► query
                                        │              │             │
                                     browser      Next.js app ◄──────┘
                                                  PostgreSQL (users, rules, incidents; never logs)
```

- **Segments.** A segment is the raw bytes plus an index file: 24 bytes per line, per-block time bounds and level and service bitsets, a Bloom filter, and a token index that maps each word to its blocks. It is written once and never edited.
- **Zero-copy where it counts.** Fields are views into the original line. A full line object is only built for the rows sent to the screen.
- **Skipping.** Time, level and service rule out blocks first. The Bloom filter then rules out segments, and the token index picks blocks. The UI shows what was skipped.
- **Detector.** Every service has its own moving average of error rate. A window counts when it is far above that average on two scales: standard deviations of the rate, and a square-root scale that suits small counts. K of N windows must agree, and a cooldown follows. The rule preview runs the same code on stored logs.
- **Back pressure.** The ingest queue is capped at 32 MB and answers 429 beyond that. Each live-tail client has a fixed queue; a slow tab loses lines and is told how many.
- **Live tail skips the web server.** The app signs a one-time, 60-second ticket and the browser connects straight to the engine.

### Limits worth knowing

- One machine, one engine. No replication.
- A line is accepted once it is in memory. If the engine process crashes, the queue (up to 32 MB) is lost; stored lines survive. A power cut can also lose what the OS had not written yet.
- Alerts look at lines whose timestamp is within a minute of now, so old imports never page you.
- Error grouping looks at the newest 20,000 error lines in the range.

## Benchmarks

Reproduce with `node scripts/bench.mjs` (Linux, Node 22+, ripgrep). Every number below comes from that script.

Machine: laptop with a 12th Gen Intel Core i5-12500H, 16 threads, in a Linux container under Docker Desktop on Windows with 8 GB of RAM visible to it. 5,000 MB of generated JSON logs. 2026-12-27.

| Measure | Target | Result | Detail |
| --- | --- | --- | --- |
| Import rate | at least 150 MB/s | **74 MB/s, missed** | median of 5 runs, slowest 39 |
| Index size on disk | no target | 18% of the logs | on top of the logs, which are stored as they are |
| Match counts equal grep | all equal | all equal | 3 queries, 47,872, 25,581, 2,101,643 lines |
| Narrow search (service, level, 1 hour) | p95 under 200 ms | p95 7.3 ms | 100 queries over HTTP, warm; cold cache not measured |
| Engine private memory | under 200 MB | peak 4 MB searching, 50 MB ingesting | RssAnon; mapped log pages counted separately, 5.6 GB while searching |
| Live-tail delay at 5,000 lines/s | p95 under 500 ms | p95 83 ms | 99,970 of 99,970 lines received, 0 dropped; excludes browser drawing |
| Full-scan search | at least 1 GB/s | 32.7 GB/s | 166 ms for a string that is nowhere in 5.4 GB; data already in memory, all 16 threads |
| Time to detect a fault | under 30 s | slowest 15.2 s | 20 runs, median 10.8 s |
| False alarms | 0 in 24 hours | 0 in 24 hours | 8 services of steady generated traffic, replayed, default rule |

The import limit here is most likely Docker's virtual disk on Windows, not the engine. On the same laptop, a 500 MB import kept entirely in memory ran at 216 MB/s (one run), and the full script on a 2-thread Linux cloud machine reached 224 MB/s.

Median search time over the whole data set, warm cache:

| Search | Emberlog | Without token index | Without index or Bloom filter | ripgrep on the raw file |
| --- | --- | --- | --- | --- |
| One trace ID (rare token) | 1.5 ms | 8.2 ms | 180 ms | 859 ms |
| service + level fields | 23 ms | 23 ms | 20 ms | 1,087 ms |
| Word that appears only during outages | 4.2 ms | 21 ms | 182 ms | 839 ms |
| Absent string | 167 ms | 160 ms | 155 ms | 1,130 ms |
| Regex | 162 ms | 152 ms | 164 ms | 1,012 ms |

Read this table honestly. ripgrep needs no import and no index, so for one search of one file it is the better tool. It also searches a single file on one thread, while Emberlog spreads its segments over all 16. And 8 GB of memory cannot hold both the raw file and Emberlog's copy, so some ripgrep runs may include disk reads.

## Deploy the demo for free

Checked in December 2026. Free plans change, so look again first.

1. **Neon**: create a free database and copy its connection string.
2. **Render**: New > Web Service, pick this repository, root directory `engine`, language Docker, instance type Free, health check path `/healthz`. Set `ENGINE_SECRET` (a long random string), `DEMO=1`, `SEGMENT_MB=16` and `RETAIN_MB=200`. Leave `WEB_URL` out for now. (`render.yaml` does the same as a Blueprint, but Render may ask for a card there.)
3. **Vercel**: import the repository with root directory `web`. Set `DATABASE_URL`, the same `ENGINE_SECRET`, `ENGINE_URL` and `ENGINE_PUBLIC_URL` (both the Render address), `DEMO=1` and a random `SETUP_KEY`. Deploy.
4. Add `PUBLIC_URL` (the Vercel address) on Vercel and redeploy. Add `WEB_URL` (the same address) on Render. The engine sends its secret to `WEB_URL`, so only ever put your own address there.

Render's free engine sleeps after 15 idle minutes, wakes in about a minute and loses its disk. The app shows a recorded incident while it wakes, and the demo logs are rebuilt. Alerts pause while it sleeps.

## Develop

```sh
cd engine && cmake -G Ninja -B build && ninja -C build && build/emberlog_tests   # needs libre2-dev, libssl-dev
cd web && npm ci && npm run dev                                                 # needs DATABASE_URL and ENGINE_SECRET
```

`-DSANITIZE=ON`, `-DTSAN=ON` and `-DFUZZ=ON` (clang) build the checked versions. CI runs all three. `node web/e2e.mjs` drives the whole product in a browser.

Third-party code, all open source: cpp-httplib (MIT), nlohmann/json (MIT), RE2 (BSD), OpenSSL (Apache 2.0), Next.js and React (MIT), pg (MIT), TanStack Virtual (MIT), Lucide (ISC), Hanken Grotesk and JetBrains Mono (OFL).