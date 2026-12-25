# SmartRail (C engine)
## Windows setup'
Deployed Website link https://smartrail01.vercel.app/
1. Install Python 3.9+ (tick "Add to PATH") and MSYS2 from msys2.org.
2. In the "MSYS2 UCRT64" terminal: `pacman -S mingw-w64-ucrt-x86_64-gcc`
3. In that terminal, inside this folder, compile (a prebuilt smartrail.exe is included):
   `gcc -std=c11 -O2 -Wall -static smartrail.c -o smartrail.exe`
4. In PowerShell, inside this folder:

       $env:MAPTILER_KEY="your_key"
       python serve.py

5. Open http://localhost:8000. Tests: `python test_smartrail.py`

`python serve.py` compiles the engine itself if it is missing or older than smartrail.c and GCC is on PATH.

## Validation and distances
serve.py rejects malformed JSON and wrong types. The C engine also rejects non-finite or negative weights, bad station numbers, impossible dates, bad phone numbers and names, and invalid saved records.
The C route reply holds the total and cumulative distances; the page only displays them.

## Flow
Page -> JSON -> serve.py -> one text line -> smartrail.exe -> JSON -> page.

## DSA in smartrail.c
| Part | Structure | Cost |
|---|---|---|
| Railway network | adjacency lists, capacity doubles when full | O(V+E) space |
| Shortest route | Dijkstra with binary min-heap | O((V+E) log V) |
| Connectivity | BFS with linked-list queue | O(V+E) |
| Waiting list | linked-list FIFO queue, rebuilt from bookings | O(1) enqueue/dequeue, O(B) rebuild |
| PNR uniqueness, lookup | linear search | O(B) |

Waiting list is strict FIFO: if the front group does not fit, nobody passes it.

## Tests and expected results
| Case | Expected |
|---|---|
| Heap 5 2 9 1 | 1 2 5 9 |
| Edges 0-1:4, 0-2:1, 2-1:2, 1-3:5; route 0 to 3 | 0,2,1,3 distance 8 |
| Route to isolated vertex 4 | error |
| 5 seats; book 4, 2, 1 | confirmed, waiting 1, waiting 2 |
| Cancel the first | both promoted |
| Restart engine | same records |

## Troubleshooting
- "gcc is not recognized": use the UCRT64 terminal.
- "C engine not found": compile (step 3).
- "Permission denied" while compiling: stop serve.py first.
- Port 8000 in use: close the other server.
- Blank map: check the key and its allowed origins.
- Route fails after restarting the server: reload the page.


## Deploy on Render (public website)
1. Push this folder's contents to a GitHub repository.
2. In Render, create **New → Web Service** and connect the repository.
3. Use these settings:
   - **Build command:** `gcc -std=c11 -O2 smartrail.c -o smartrail`
   - **Start command:** `python serve.py`
4. Add environment variable `MAPTILER_KEY` with your MapTiler public browser key.
5. Add a Render **Persistent Disk** mounted at `/var/data`.
6. Add environment variable `SMARTRAIL_DATA=/var/data/bookings.json`.
7. Deploy. Render supplies `PORT`; the server listens on `0.0.0.0`.

The HTTP bridge serves the HTML page and API from the same public origin. The C engine remains responsible for graph algorithms and booking rules. The Windows `smartrail.exe` is not used on Render; the build command compiles `smartrail.c` into a Linux executable.

**Important:** this project is a demonstration booking system, not an official railway reservation service. Before accepting real personal data or public bookings, add authentication/abuse protection, privacy controls, backups, and production-grade storage.
