# Optimization opportunities

The ranking below is from the Mac mini M4 `-O2` baseline in `RESULTS.md`, measured before the correctness fixes. A gain marked as an estimate was not measured as a patch. Nothing here is an invitation to drop bounds checks, allocation freedom, non-power-of-two capacities, or the shared C core.

Items 1–3 below, and the `writable_contiguous` length fix, are now in the headers. `RESULTS.md` still records the pre-fix run. The speed items (ring index wrap, typed `HashMap` probe) are not implemented.

Headline speedup is ETL time divided by MemKit time. The platform figure is **0.681**: across the five containers, with each operation weighted equally, ETL is faster on this host. Stack is the MemKit win (**1.185**). Vector is tied as a container (**0.960**). Queue (**0.639**), ring (**0.753**), and hashmap (**0.268**) are ETL wins. LTO and `-O3` leave that order in place. `-Os` moves ring to about 1.0 and leaves hashmap near 0.30.

## Top 5

1. Stop `open_probe` from reporting a hit when the scan never saw the key.
2. Make `copy_assign` end the old object's lifetime.
3. Pass move-out from `Ring::pop_front`, the way `Queue` already does.
4. Replace the runtime `% capacity_` in the ring index with a wrap, including a power-of-two mask when the capacity allows it.
5. Give the C++ `HashMap` a typed hot path so hash, equality, and copy are not indirect calls, and stop copying the key and value before `put`.

Items 1–3 were correctness defects and are fixed. Items 4 and 5 are the largest measured speed gaps on the pre-fix baseline and are still open. Re-measure after either one lands.

## 1. Open-address probe returns occupied after a full scan

Fixed. A finished scan that never saw the key now returns not-found, and insert reuses the first deleted slot. The notes below are the pre-fix evidence.

- Containers and operations: `HashMap` `lookup_miss` at 100% load, and any later `remove` of a missing key on a table with no empty slot. 120 `lookup_miss` rows failed in the O2 run, including collision and constant-capacity cases.
- Source: `open_probe` in `include/memkit/detail/hashmap_map_core.hpp`. After `bucket_count_` probes it returns `hashmap_slot_state::occupied` even when the key was not equal to any slot. `open_contains` treats that as a hit. `open_put` then returns `status::full` instead of reusing a deleted slot when no empty slot was seen. `open_remove` destroys the slot the probe landed on.
- Evidence: every primary capacity, for every element type, `contains(missing)` is true on a full table. ETL `find` is not. The mixed script passes only because it leaves one slot empty.
- Bottleneck: the scan has no distinct "not found" result once every slot is occupied or deleted.
- Proposal: if the scan finishes without an empty slot or an equal key, return a not-found state. On insert, reuse `first_deleted` when one was recorded. Do not destroy a slot whose key did not match. Keep linear probing and caller-provided slots.
- Estimated gain: this is a correctness fix. It does not, by itself, close the lookup gap below. Lookup of keys that do exist is already timed and is the separate item 5.
- Complexity: localized, but the function is in the shared map core.
- Memory: none. Open addressing already uses less RAM than ETL's node pool plus buckets (`uint32_t` capacity 1024 is 12,616 bytes versus 32,848).
- Portability: portable.
- Shared core: C and C++ both call this probe. The C API tests need to cover a full table and a table of only deleted slots.
- Risk: a wrong not-found result would hide live keys. The existing hashmap tests plus the benchmark's miss and mixed checks are the regression set.

## 2. `copy_assign` constructs over a live object

Fixed. Non-trivial types use assignment, or destroy-then-construct when assignment is not available. Trivial types still use `memcpy`. The C++ `HashMap` uses that assign path. The notes below are the pre-fix evidence.

- Containers and operations: non-trivial `HashMap::get` and `HashMap::put` of an existing key. Also any container that assigns through `typed_element_policy`.
- Source: `typed_element_policy::copy_assign` in `include/memkit/detail/element_policy.hpp` calls `copy_construct`, which placement-news and does not run the old destructor.
- Evidence: the unsanitized lifetime probe records 1 extra construction on `get` (a real assign would add 0) and 2 constructions on an updating `put` (the temporary accounts for 1). Those two operations are `correctness=fail` and were not timed.
- Proposal: destroy the live destination, then construct, or call the assignment operator when the type provides one. Trivial types can keep the `memcpy`.
- Estimated gain: unblocks non-trivial get and update. The trivial update gap (operation speedup **0.082**) is the hash path in item 5, not this function.
- Complexity: small function, wide blast radius.
- Memory: none.
- Portability: portable. Must stay valid with `-fno-exceptions`.
- Shared core: the policy is the one the C++ containers install. A change has to match what the C core expects for bytes it does not treat as C++ objects.
- Risk: high if a trivial type starts taking a destructor, or if destroy runs on uninitialized memory. Gate it on `!is_trivially_copyable` and cover get, update, and a type whose destructor has a side effect.

## 3. `Ring::pop_front` does not destroy the source

Fixed. `Ring::pop_front` now passes move-out, matching `Queue`. The notes below are the pre-fix evidence.

- Containers and operations: non-trivial `Ring` pop, push/pop pair, and fill/drain. Twelve capacities each, all failed. Push, unwrapped scan, front, back, and clear still passed and were timed.
- Source: `Ring::pop_front` in `include/memkit/containers/ring.hpp` calls `core_.pop_front(out)` and leaves `move_out` at its default false. `extract_slot` in `ring_buffer_core.hpp` then copy-constructs and does not destroy the slot. `Queue::pop_front` passes true.
- Evidence: push N non-trivial values, pop N, clear, and the live-object balance equals N.
- Proposal: pass `move_out=true`, matching `Queue`. Do not add a bench-only back door.
- Estimated gain: correctness. Trivial ring pop is a separate, already-valid ETL win (operation speedup **0.621**) caused by the index in item 4.
- Complexity: one argument at the call.
- Memory: none.
- Portability: portable.
- Shared core: the core already implements move-out. Queue uses it.
- Risk: low if the queue tests are the model. Callers who depended on the source remaining alive would break; that dependence is undefined for a non-trivial type.

## 4. Ring index uses integer division

- Containers and operations: `Ring` push (operation speedup **0.217**), pop (**0.621**), push/pop pair (**0.556**), fill/drain (**0.453**). `Queue` enqueue (**0.358**), dequeue (**0.586**), pair (**0.648**), fill/drain (**0.549**). Sequential scan is a tie (**0.982**) because both sides already pay an index.
- Source: `ring_buffer_core::advance` and `logical_index` in `include/memkit/detail/ring_buffer_core.hpp`. Both compute `(index + delta) % capacity_` with a runtime capacity.
- Evidence: at `uint32_t` capacity 64, ring push is 7.36 ns versus 0.57 ns. The same shape holds for `uint64_t`. `out/asm/probe.s` shows `udiv`/`msub` in the MemKit ring loop. The ETL `circular_buffer<uint32_t, 64>` loop compares against 65 and wraps with `csinc`. Stack, which does not use this index, is a MemKit win on push (**1.154**).
- Bottleneck: a divide in the hot index update. ETL pays a compare because its capacity is a compile-time constant, and its usable size is N with an N+1 slot buffer.
- Proposal: if `capacity_` is a power of two, mask. Otherwise compare and subtract, which is the portable form of ETL's wrap and stays correct for 15, 31, 63, and 100. Apply it to `advance` and `logical_index` so queue and ring move together. Do not require the caller to round the capacity up, and do not add an N+1 slot unless the public capacity stays N and the extra byte is explicit.
- Estimated gain: estimate, from the measured gap and the `udiv` in the probe, a large fraction of the ring-push and queue-enqueue difference on this host, on the order of 2–4× for those two operations. Cortex-M4 integer divide is slower than the M4's, so a later STM32 run is likely to show a wider gap for the same source. That wider gap was not measured here.
- Complexity: medium. Every wrap site in the ring core should use the helper, including bulk commit.
- Memory: none if the buffer length stays N.
- Portability: portable. No assembly.
- Shared core: queue, ring, and byte ring share it. Stack does not.
- Risk: an off-by-one wrap fails the existing wrap-order checks. Keep those checks in the benchmark. Power-of-two and non-power-of-two capacities both have to pass.

## 5. Hash hot path is type-erased, and `put` copies twice

- Containers and operations: `HashMap` insert (**0.327**), lookup hit (**0.136**), lookup copy (**0.265**), update (**0.082**), erase (**0.268**), mixed (**0.307**). Iterate is a MemKit win (**1.262**) because the open-address array is contiguous and ETL walks a chain.
- Source: `put_impl` in `include/memkit/containers/hashmap.hpp` copy-constructs a key temporary and a value temporary, then calls the core. `rebuild_policies` stores function pointers. `open_probe` calls `hash` and `equal` through those pointers (`blr` in `probe.s`) and reduces the hash with `udiv`/`msub` on every probe step. ETL's `unordered_map` inlines `ProbeHash` and walks a chain; its bucket modulus is one divide, not one per probe.
- Evidence: `uint32_t` capacity 1024 lookup hit is 58.79 ns versus 1.07 ns. Insert at that size is 63.63 ns versus 6.53 ns. The collision scenario's workload geomean is **0.200**, so the gap remains when every key hashes to 1, which means the function-pointer and probe loop still matter when the algorithmic difference is at its worst. `-Os` text for a `uint32_t` map of 64 slots is 3,808 bytes versus 1,492.
- Bottleneck: indirect hash and equality, a modulus per probe, and two extra copies on insert. The algorithms also differ: open addressing versus chaining. Equal element counts are not equal RAM, and MemKit is the smaller one.
- Proposal: keep open addressing. For the C++ API, instantiate hash, equality, and the element operations as templates (or as a non-type-erased policy object the compiler can see) so the hot probe inlines. Leave the function-pointer core for the C API. Fold `put_impl`'s copies into the slot construction the core already performs. A power-of-two bucket count can mask the probe the same way as item 4; non-power-of-two bucket counts still need a divide or a documented rejection. Do not rewrite the map as a chain just to match ETL. That would spend the RAM advantage (about 2.6× at `uint32_t` 1024) to imitate a different container.
- Estimated gain: estimate, lookup and update are the operations with room for several times, because the measured ratios are 7× and about 12× and the probe assembly is dominated by `blr` and `udiv`. Insert has extra copies on top of that. How much a typed probe actually recovers has to be re-measured. Text size might rise if every key/value pair emits its own probe, or fall if small programs stop pulling the type-erased core. That is unknown.
- Complexity: high, because the C and C++ cores meet in `hashmap_map_core`.
- Memory: the proposal keeps the current slot array.
- Portability: portable. No per-architecture hash.
- Shared core: the C API should keep working on the type-erased entry points. A second, templated probe used only from C++ is the lower-risk split.
- Risk: high if the typed probe and the type-erased probe disagree on deleted slots. Item 1 has to land first, and both probes have to share it.

## Also worth doing, after the five

### `emplace_back` builds a temporary

`Vector::emplace_back` in `vector.hpp` constructs a `T` and move-pushes it. ETL constructs in the spare slot. Operation speedup **0.360**. At capacity 64, `uint32_t` is 1.09 ns versus 0.29 ns and `NonTrivial` is 1.84 ns versus 0.52 ns. Constructing in the reserved slot removes the temporary and the move. Estimate: most of that emplace gap, for trivial and non-trivial types. Complexity is low and limited to the C++ vector API. The vector container speedup is already 0.960, and `pop_back` is a MemKit win at **1.625**, so this is a local fix rather than a container rewrite.

### `writable_contiguous` length is wrong when the ring has wrapped

Fixed. The window is the linear free run that starts at the write index. The pre-fix behavior was: `writable_contiguous` in `ring_buffer_core.hpp` returns `capacity_ - count_` when `head_ >= tail_`, which is the total free count rather than the contiguous run, and returns `head_ - tail_` when `head_ < tail_`, which underflows. `bulk_wrapped` failed for every trivial type. The empty-buffer `bulk_push` is a MemKit win (**3.551**): one memcpy versus ETL's per-element push. `commit_write` still does not construct elements, so non-trivial bulk stays unsupported. The wrapped path was unscored on the pre-fix run.

### `Ring::set_policy` ignores the caller

`set_policy` in `ring.hpp` discards its argument, and `init(byte*, capacity)` forces `ring_policy::none`. ETL overwrites when full. Those rows are `not_comparable` and have no speedup. Plumbing the policy through the caller-storage `init` is a behavior fix, not a speed patch. It must not change the default reject-when-full result that existing callers see from `init` today.

### Vector insert and erase

MemKit `Vector` has no insert or erase. Those rows are `unsupported` (876 unsupported rows in the O2 file, across the containers that lack an operation). Adding them would complete the API comparison. It is not required to explain the measured vector result, and it should not be shaped around ETL's middle-insert self-reference change on master.

## Do not do these to win the table

- Removing bounds checks. Both libraries check in this build. Vector index is a MemKit win (**1.155**) with the checks on.
- Replacing open addressing with chaining to copy ETL. MemKit's hashmap RAM is already lower, and iterate is already faster.
- Specializing only power-of-two capacities and rejecting the others. The matrix includes 15, 31, 63, and 100, and those have to stay correct.
- Architecture-specific assembly for the M4 divide. The wrap and the mask are portable and are what a Cortex-M4 port would want as well.
- Weakening ETL, calling private MemKit functions, or constant-folding the headline capacity. The constant-capacity hashmap scenario is already outside the headline.

## What to re-measure after any one of these

The same host command, `make -f benchmarks/etl/Makefile host`, on a tree that changes only that item. A failed correctness row still drops that operation's speedup. The STM32F446, ESP32-S3, and ESP32-P4 ports are in place and were not run; a modulo or indirect-call change should be timed on those counters before anyone treats the host estimate as the embedded gain.
