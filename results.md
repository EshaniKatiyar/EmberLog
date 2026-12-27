Machine: 12th Gen Intel(R) Core(TM) i5-12500H, 16 threads, 8 GB RAM, linux x64. 5,000 MB of generated JSON logs. 2026-12-27.

| Measure | Target | Result | Detail |
| --- | --- | --- | --- |
| Import rate | at least 150 MB/s | 224 MB/s | median of 5 runs, slowest 39 |
| Index size on disk | no target | 18% of the logs | on top of the logs, which are stored as they are |
| Match counts equal grep | all equal | all equal | 3 queries, 47,872, 25,581, 2,101,643 lines |
| Narrow search (service, level, 1 hour) | p95 under 200 ms | p95 7.3 ms | 100 queries over HTTP, warm; not measured, needs root |
| Engine private memory | under 200 MB | peak 4 MB searching, 50 MB ingesting | RssAnon; mapped log pages counted separately, 5.6 GB while searching |
| Live-tail delay at 5,000 lines/s | p95 under 500 ms | p95 83 ms | 99,970 of 99,970 lines received, 0 dropped; excludes browser drawing |
| Full-scan search | at least 1 GB/s | 32.7 GB/s | 166 ms for a string that is nowhere in 5.4 GB, warm |
| Time to detect a fault | under 30 s | slowest 15.2 s | 20 runs, median 10.8 s |
| False alarms | 0 in 24 hours | 0 in 24 hours | 8 services of steady generated traffic, replayed, default rule |

Median search time over the whole data set, warm cache:

| Search | Emberlog | Without token index | Without index or Bloom filter | ripgrep on the raw file |
| --- | --- | --- | --- | --- |
| One trace ID (rare token) | 1.5 ms | 8.2 ms | 180 ms | 859 ms |
| service + level fields | 23 ms | 23 ms | 20 ms | 1,087 ms |
| Word that appears only during outages | 4.2 ms | 21 ms | 182 ms | 839 ms |
| Absent string | 167 ms | 160 ms | 155 ms | 1,130 ms |
| Regex | 162 ms | 152 ms | 164 ms | 1,012 ms |
