# Log Viewer • WinZero 1.1

Open a UTF-8 log with `WinZeroLogViewer.exe "C:\logs\service.log"`, drop a file on the window, or press Ctrl+O. The first page is available while indexing continues. The title shows the full path of the active file. Three tab-separated fields are displayed as time, level and message. A plain line occupies the message column.

| Input | Action |
|---|---|
| Ctrl+F, Enter or Find | Filter by a literal, case-sensitive UTF-8 substring |
| Esc in the window | Remove the filter |
| F4, Sort or the first column heading | Reverse line order, retaining the selected record |
| Up / Down, Home / End, Page Up / Page Down | Navigate the current result |
| Mouse wheel or vertical scrollbar | Change the visible range |
| Left / Right | Pan the data columns while keeping the line number in place |

A filtered-out selection is retained by original line ID until the file changes. The line ID is one-based and local to the current document generation. Two identical messages have independent IDs. Only the visible list is mirrored to native accessibility controls. The label includes the position in the full result.

## Build and repeat

From a source checkout, use the standard `./build.ps1 -Config Release`. For an extracted SDK, use a Visual Studio developer shell. Set `$sdk` to the extracted SDK directory. Keep the output directory separate from the SDK.

```powershell
cmake -S "$sdk/share/WinZero/examples/log_viewer" -B build/viewer -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$sdk"
cmake --build build/viewer
ctest --test-dir build/viewer --output-on-failure --no-tests=error
python "$sdk/share/WinZero/bench/logdata.py" build/logs
./build/viewer/WinZeroLogViewer.exe build/logs/million.log
```

The fixture generator creates a fresh directory, a manifest with expected hashes, and logs with repeated values, UTF-8 and CRLF boundaries, empty and invalid content. For optional thumbnails pass `--images DIR`, where DIR contains trusted local PNG files named 0.png through 199.png. The viewer maps each line ID modulo 200 to a category image and displays a fallback tile for missing images. It never interprets a line as an external file path.

## Delivery, cancellation and ownership

- `winzero/blocks.h` adds `BlockReader` to base. Each operation uses an explicit 64-bit offset. A read fills caller-owned bytes and returns a state and byte count. End may include bytes. Changed or cancelled data must be discarded for publication. Walk lends its span only until the callback returns. The open view checks identity, length and last-write metadata. These checks detect changes and do not provide a transactional snapshot. Reopen after log rotation.
- `winzero/table.h` adds `VirtualTable` on core. Supply a memory-backed `RowSource`. Its Read must return stable, distinct IDs with positive finite heights. The first column displays the ID, followed by tab-delimited cells. Use Show with a new revision after reordering or replacing content, Refresh to restore the anchor and ScrollTo for DIP offsets. An unmapped selection is kept until the caller explicitly clears it. The caller sets up input and forwards LBN_SELCHANGE to PeerSelection. Restrict table and HWND operations to the owning thread.
- `winzero/region.h` adds `RegionWindow` on core. PaintArea receives a clipped physical-pixel rectangle. RegionKey must change with data, font, selection or visual effects. Specify the fixed header in FixedOverlayPx and expand a partial text band to whole rows with ExpandDamage. VisibleHits describes the complete visible click map. Use ordinary Invalidate for uncertain state, layout changes and transient overlays. Existing AppWindow clients retain their original full-paint path.
- `winzero/decoder.h` adds `ImageDecoder` on images. A worker creates and releases its own WIC factory and COM scope on the same thread. A cache owns completed thumbnails up to 64 MiB by default. Client-held results and source buffers use additional memory.
- `winzero/open_request.h` adds typed requests above the original second-instance callback. With a viewer already running, call `WinZeroLogViewer.exe --open REQUEST_ID "C:\logs\service.log"`. Generate an ID with `[guid]::NewGuid().ToString("N")`. The primary process queues the document and answers status checks after painting. The sender waits for up to 10 seconds. Success is exit 0, rejected admission is 4, failure to open is 13, cancellation is 14 and timeout is 17. A retry of the same ID and path shares the original result. A conflicting path is rejected. History is limited to 64 admitted IDs for the lifetime of that window. Use a fresh ID for a separate open. If no instance exists the launched process owns the interactive window.

The example uses independent lanes for visible pages, indexing and thumbnails. Only the latest pending job in each lane survives and each publication checks a generation or request sequence. The first page contains up to 256 lines. Read blocks are at most 1 MiB, with up to 4 MiB for one complete line. Indexing stops at 16,777,216 lines. Visible text is capped at 4,096 UTF-8 bytes plus an ellipsis. Filtering uses the original line offsets and a separate vector of matching IDs. The index and matches each cost eight bytes per entry plus vector capacity. Do not retain borrowed buffers after a callback.

## Measurement

`--full` forces full frames. `--delay-index 5000` delays initial indexing to check interaction during slow work. `--stats FILE` writes counters on normal shutdown when FILE is new. Use only a private test directory. `bench/logrun.py` validates a per-launch identifier, row digests, scroll result, last row and search matches. Shell, first page, scroll, index, first match and completed search have separate timestamps. The automated test paths do not change installed applications.

## Search measurements in 1.2

The exercise waits for the full index, then issues a literal search using the completed offsets. The 1.1 exercise kept the preview index and performed a second indexing pass. For a like-for-like comparison also measure a 1.1 control with the completed index assigned before the query. Record the original timings separately.

The existing completion stamp still ends at publication. The additional match paint stamp requires the displayed first hit, its row ID and a digest of its text. Scan counts cover the complete index and filter passes only. Index bytes are reserved offsets and matches. Capture process memory separately. Cancellation and failure keep the last valid page intact.
