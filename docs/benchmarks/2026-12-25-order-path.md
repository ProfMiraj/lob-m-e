# The way of an order through the ops service, 2026-12-25 (T39)

The orders of the pages go through the Python ops service to the C++ core. This report says what this step costs for one
command, and how the service carries 20 open trade pages and one fast person. It measures no highest number of orders a second.

The numbers in this report are from before the owner check in the core (T40), which compares the account of each cancel and
amend with the account of the order: the check came after the runs, and nobody measured what it costs.

There are two measurements, on different machines, and this report never blends them:
- **The cost of one command:** the same new order and the same cancel, by turns direct to the core and through the ops service.
  Without containers, on the Mac.
- **The load of the pages:** in the containers of `deploy/`, on two CI runners, where the ops service has 0.2 CPU.

## Headline

Each value is the difference between the two ways, pair by pair. It is the median of 5 runs, then the lowest and the highest run.

| Command | Other open orders of the person | p50 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|
| new order | 0 | 0.49 (0.47 to 0.49) | 1.42 (1.05 to 2.63) | 4.65 (2.76 to 24.80) |
| new order | 900 | 0.49 (0.48 to 0.51) | 1.78 (1.29 to 4.61) | 16.33 (9.93 to 173.65) |
| cancel | 0 | 0.74 (0.73 to 0.75) | 1.74 (1.30 to 3.34) | 13.16 (2.37 to 37.63) |
| cancel | 900 | 3.16 (3.12 to 3.18) | 5.79 (4.61 to 7.64) | 25.55 (16.13 to 39.32) |

- Before each cancel and each amend, the service reads all open orders of the person from the core (at most 1000), to know the
  owner. So the cost of a cancel grows with the open orders of the person, and a new order has no such read.
- The p99 of a difference is not the difference of the two p99.

## The cost of one command

Both ways, all 5 runs together: the median of the runs, then the lowest and the highest run.

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.47 (0.45 to 0.49) | 0.62 (0.54 to 0.73) | 1.02 (0.86 to 1.85) | 12.50 (2.48 to 15.74) |
| 0 | new order | service | 1000 | 0.94 (0.92 to 0.99) | 1.24 (1.08 to 1.41) | 2.03 (1.50 to 3.50) | 5.32 (3.47 to 25.19) |
| 0 | new order | difference | 1000 | 0.49 (0.47 to 0.49) | 0.69 (0.58 to 0.78) | 1.42 (1.05 to 2.63) | 4.65 (2.76 to 24.80) |
| 0 | cancel | direct | 1000 | 0.45 (0.44 to 0.46) | 0.60 (0.52 to 0.69) | 1.09 (0.83 to 2.84) | 9.79 (1.05 to 40.74) |
| 0 | cancel | service | 1000 | 1.20 (1.18 to 1.21) | 1.48 (1.30 to 1.62) | 2.39 (1.75 to 4.08) | 14.04 (2.84 to 38.21) |
| 0 | cancel | difference | 1000 | 0.74 (0.73 to 0.75) | 0.94 (0.84 to 1.03) | 1.74 (1.30 to 3.34) | 13.16 (2.37 to 37.63) |
| 900 | new order | direct | 1000 | 0.46 (0.45 to 0.50) | 0.68 (0.55 to 0.72) | 1.54 (1.01 to 1.95) | 14.88 (2.95 to 89.57) |
| 900 | new order | service | 1000 | 0.96 (0.93 to 1.03) | 1.29 (1.15 to 1.38) | 2.38 (1.79 to 5.47) | 17.33 (10.48 to 174.40) |
| 900 | new order | difference | 1000 | 0.49 (0.48 to 0.51) | 0.70 (0.64 to 0.77) | 1.78 (1.29 to 4.61) | 16.33 (9.93 to 173.65) |
| 900 | cancel | direct | 1000 | 0.45 (0.44 to 0.47) | 0.67 (0.54 to 0.71) | 1.28 (0.93 to 1.88) | 9.26 (7.80 to 26.47) |
| 900 | cancel | service | 1000 | 3.63 (3.56 to 3.67) | 4.08 (3.82 to 4.18) | 6.65 (5.28 to 9.82) | 29.25 (16.85 to 40.01) |
| 900 | cancel | difference | 1000 | 3.16 (3.12 to 3.18) | 3.50 (3.34 to 3.58) | 5.79 (4.61 to 7.64) | 25.55 (16.13 to 39.32) |

### Each run

**Run 1**

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.49 | 0.69 | 1.75 | 12.50 |
| 0 | new order | service | 1000 | 0.99 | 1.32 | 2.37 | 5.32 |
| 0 | new order | difference | 1000 | 0.49 | 0.71 | 1.55 | 4.65 |
| 0 | cancel | direct | 1000 | 0.46 | 0.67 | 1.13 | 6.15 |
| 0 | cancel | service | 1000 | 1.21 | 1.58 | 2.66 | 14.04 |
| 0 | cancel | difference | 1000 | 0.75 | 0.99 | 2.20 | 13.16 |
| 900 | new order | direct | 1000 | 0.49 | 0.70 | 1.95 | 71.54 |
| 900 | new order | service | 1000 | 1.01 | 1.36 | 5.47 | 17.33 |
| 900 | new order | difference | 1000 | 0.50 | 0.77 | 4.61 | 16.33 |
| 900 | cancel | direct | 1000 | 0.46 | 0.68 | 1.76 | 26.47 |
| 900 | cancel | service | 1000 | 3.65 | 4.15 | 9.82 | 29.25 |
| 900 | cancel | difference | 1000 | 3.17 | 3.54 | 7.64 | 25.55 |

**Run 2**

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.46 | 0.62 | 1.02 | 9.08 |
| 0 | new order | service | 1000 | 0.94 | 1.24 | 2.03 | 3.47 |
| 0 | new order | difference | 1000 | 0.49 | 0.69 | 1.42 | 2.76 |
| 0 | cancel | direct | 1000 | 0.45 | 0.60 | 1.09 | 15.15 |
| 0 | cancel | service | 1000 | 1.20 | 1.48 | 2.39 | 9.92 |
| 0 | cancel | difference | 1000 | 0.74 | 0.94 | 1.74 | 9.53 |
| 900 | new order | direct | 1000 | 0.50 | 0.72 | 1.86 | 89.57 |
| 900 | new order | service | 1000 | 1.03 | 1.38 | 4.28 | 23.88 |
| 900 | new order | difference | 1000 | 0.51 | 0.77 | 3.84 | 23.34 |
| 900 | cancel | direct | 1000 | 0.47 | 0.71 | 1.88 | 8.30 |
| 900 | cancel | service | 1000 | 3.67 | 4.18 | 7.82 | 22.13 |
| 900 | cancel | difference | 1000 | 3.18 | 3.58 | 7.13 | 21.16 |

**Run 3**

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.48 | 0.73 | 1.85 | 13.56 |
| 0 | new order | service | 1000 | 0.98 | 1.41 | 3.50 | 25.19 |
| 0 | new order | difference | 1000 | 0.49 | 0.78 | 2.63 | 24.80 |
| 0 | cancel | direct | 1000 | 0.46 | 0.69 | 2.84 | 40.74 |
| 0 | cancel | service | 1000 | 1.21 | 1.62 | 4.08 | 38.21 |
| 0 | cancel | difference | 1000 | 0.75 | 1.03 | 3.34 | 37.63 |
| 900 | new order | direct | 1000 | 0.46 | 0.68 | 1.54 | 11.56 |
| 900 | new order | service | 1000 | 0.96 | 1.29 | 2.38 | 174.40 |
| 900 | new order | difference | 1000 | 0.49 | 0.70 | 1.78 | 173.65 |
| 900 | cancel | direct | 1000 | 0.45 | 0.67 | 1.28 | 7.80 |
| 900 | cancel | service | 1000 | 3.63 | 4.08 | 6.65 | 40.01 |
| 900 | cancel | difference | 1000 | 3.16 | 3.50 | 5.79 | 39.32 |

**Run 4**

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.47 | 0.56 | 0.94 | 2.48 |
| 0 | new order | service | 1000 | 0.94 | 1.13 | 1.72 | 4.35 |
| 0 | new order | difference | 1000 | 0.47 | 0.65 | 1.21 | 3.87 |
| 0 | cancel | direct | 1000 | 0.45 | 0.55 | 0.83 | 1.05 |
| 0 | cancel | service | 1000 | 1.20 | 1.36 | 2.07 | 15.82 |
| 0 | cancel | difference | 1000 | 0.73 | 0.90 | 1.54 | 15.19 |
| 900 | new order | direct | 1000 | 0.46 | 0.60 | 1.01 | 14.88 |
| 900 | new order | service | 1000 | 0.95 | 1.20 | 1.88 | 15.27 |
| 900 | new order | difference | 1000 | 0.49 | 0.67 | 1.35 | 14.96 |
| 900 | cancel | direct | 1000 | 0.45 | 0.58 | 1.01 | 9.26 |
| 900 | cancel | service | 1000 | 3.60 | 3.90 | 5.28 | 32.57 |
| 900 | cancel | difference | 1000 | 3.14 | 3.40 | 4.61 | 32.16 |

**Run 5**

| Other open orders | Command | Way | Count | p50 (ms) | p90 (ms) | p99 (ms) | max (ms) |
|---|---|---|---|---|---|---|---|
| 0 | new order | direct | 1000 | 0.45 | 0.54 | 0.86 | 15.74 |
| 0 | new order | service | 1000 | 0.92 | 1.08 | 1.50 | 7.85 |
| 0 | new order | difference | 1000 | 0.47 | 0.58 | 1.05 | 7.42 |
| 0 | cancel | direct | 1000 | 0.44 | 0.52 | 0.90 | 9.79 |
| 0 | cancel | service | 1000 | 1.18 | 1.30 | 1.75 | 2.84 |
| 0 | cancel | difference | 1000 | 0.73 | 0.84 | 1.30 | 2.37 |
| 900 | new order | direct | 1000 | 0.45 | 0.55 | 1.01 | 2.95 |
| 900 | new order | service | 1000 | 0.93 | 1.15 | 1.79 | 10.48 |
| 900 | new order | difference | 1000 | 0.48 | 0.64 | 1.29 | 9.93 |
| 900 | cancel | direct | 1000 | 0.44 | 0.54 | 0.93 | 19.82 |
| 900 | cancel | service | 1000 | 3.56 | 3.82 | 5.28 | 16.85 |
| 900 | cancel | difference | 1000 | 3.12 | 3.34 | 4.83 | 16.13 |

## The load of the pages, in the containers

20 people have an open trade page, each with a read of the open orders every 2 seconds. One person sends 10 orders a second. All of
it goes for 60 seconds through Caddy to the ops service, which has 0.2 CPU and 1 GiB of memory there (`deploy/docker-compose.yml`).

On an x86 runner (the job "compose config, caps, up, health"):

```text
load: 60 seconds to https://localhost: 20 pages of 20 people, each with a read every 2 seconds, and 1 person with 10 orders a second
  reads: 600 x 200; p50 5.9 ms, p90 6.9 ms, p99 82.3 ms, max 97.6 ms
  orders: 549 x 200, 51 x 429 rate_limited; p50 6.4 ms, p90 7.5 ms, p99 82.9 ms, max 90.3 ms
  bounds: held
```

On an arm64 runner (the job "restore drill (arm64)"):

```text
load: 60 seconds to https://localhost: 20 pages of 20 people, each with a read every 2 seconds, and 1 person with 10 orders a second
  reads: 600 x 200; p50 5.5 ms, p90 6.4 ms, p99 45.4 ms, max 47.3 ms
  orders: 551 x 200, 49 x 429 rate_limited; p50 6.1 ms, p90 6.9 ms, p99 22.8 ms, max 56.5 ms
  bounds: held
```

The two blocks come from [one CI run](https://github.com/ProfMiraj/lob-m-e/actions/runs/51840112842) on a throwaway branch
(#96, closed without a merge). Its only change makes the service `load` end with 1 after it printed its numbers, because the log
of a good run does not show them. So both jobs are red there. The bounds, which each CI run with this compose file checks:

| Bound | x86 | arm64 |
|---|---|---|
| No answer 503 | held: 0 | held: 0 |
| No connection that ends without an answer | held: 0 | held: 0 |
| Each read takes less than 3 seconds | held: 97.6 ms at most | held: 47.3 ms at most |

- **The answers 429.** 51 (x86) and 49 (arm64) of the 600 orders got 429 `rate_limited`. The limit is 10 commands in any second, and
  the person sends exactly 10 a second. So an order that arrives a little early is the 11th in its second.
- A time starts when the request is due, not when it leaves. So a late sender counts against the time.
- In CI, the core has 0.8 CPU and not the 1.0 of production: the other 0.2 go to the load script, so that all containers stay in
  the limit that CI checks.

## Method of the cost

- **Runs:** 5, one after the other, all of them in this report. Each run starts a new core and a new ops service, with an empty log.
- **Pairs:** 1000 for each number of open orders. In a pair, one way sends an order and cancels it, then the other way does the same.
  The way that goes first changes with each pair. 30 pairs before each measurement do not count.
- **The other open orders:** first 0, then 900 of each person. All rest at one price, 1.00, and nothing trades.
- **People:** 3, by turns. The limits stay on: 10 commands a second for each person and 50 for all. The script sends at most 40 a second,
  one after the other. A refused command would end the script, and it would write no file.
- **Connections:** a new one for each request, on both ways, because the ops service closes its connection after each answer.
- **A time** starts before the connection opens and ends when the whole answer is there and read as JSON. It is the time of the client.
- **Percentiles:** exact, nearest rank over the values of one run. Over the runs: the median, the lowest and the highest one.
- **Hardware and system:** Apple M2, 8 cores, macOS-15.5-arm64-arm-64bit.
- **Compiler and Python:** Apple clang version 17.0.0 (clang-1700.0.13.5), `Release`; Python 3.11.10.
- **Code:** commit `6c8db647078c29ac2bc100ebd94610d1827f0157`, with no changed file.
- **Log:** the core answers after the `fsync(2)` of the command, on both ways.
- **Source:** `2026-12-25-order-path.json` in this folder, unchanged, holds every value of this part except the machine state.
- **Trials:** short runs came before, to test the script. Their numbers are not published and not used here.

## Machine state

The Mac was on its charger, Low Power Mode was off, and no other core or ops service ran. Spotlight was quiet before
the start. But the Mac was in use, not idle:
- A web browser and an editor were open.
- During runs 1 and 2, the session that started the measurement also read files and ran a few short commands.
- A small script of another task sent a few HTTPS requests about once a minute, at the lowest priority.
- The benchmark of another ticket ended directly before run 1, so the load average there still holds it.

No run was repeated, and none was left out.

| Before run | Start (UTC) | Load (1, 5, 15 min) |
|---|---|---|
| 1 | 21:29:10 | 3.50, 3.47, 3.29 |
| 2 | 21:34:08 | 1.37, 2.23, 2.75 |
| 3 | 21:39:05 | 2.78, 2.31, 2.61 |
| 4 | 21:44:02 | 2.26, 2.03, 2.38 |
| 5 | 21:48:59 | 1.38, 1.52, 2.02 |

## Limits

- **No highest number of orders a second.** The script sends one command after the other, at most 40 a second. The load of the pages is one
  fixed load, not a search for the limit.
- **The cost is that of a client on the same machine.** There is no network, no browser, no page server and no Caddy in it.
- **A new connection on both ways.** A program that keeps its connection to the core open saves the connection on the direct way. So
  against such a program, the difference is larger.
- **An amend is not measured.** The service makes the same read before it as before a cancel.
- **900 orders at one price.** The answer to the read has 900 orders, so its size does not depend on the prices. But no run has more than
  900, and from 1000 on the service reads no more of them.
- **The cost does not hold for the containers:** there the ops service has 0.2 CPU, on another machine. The load of the pages there
  shows that the bounds hold, not what one command costs.
- **Two CI runners, one run on each** for the numbers of the load. A runner is a shared machine. Its processor can change from run
  to run.
- The cost and the load are from different machines, so do not compare their times.

## Commands

```bash
cmake -S core -B core/build -DCMAKE_BUILD_TYPE=Release
cmake --build core/build --target lob_core
python3 research/order_path_cost.py core/build/lob_core docs/benchmarks/2026-12-25-order-path.json   # about 23 minutes
```

The load, against a started stack of `deploy/README.md`. `LOB_OPS_TOKENS` holds the setting of the ops service, with 21 people that each have an
account:

```bash
python3 research/page_load.py https://localhost
```
