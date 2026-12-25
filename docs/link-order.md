# Link order

**Retrain a port's link order after an engine update that touches hot code.**
Nothing fails if you don't. The game only gets slower.

The Old 3DS has a 16 KiB instruction cache and only main memory behind it. A
picture runs far more code than that, so where each function sits in the program
decides thousands of cache misses. Each port therefore links its busiest
functions in a trained order, `tools/game/hot_order.ld`, written by
`tools/layout/hot_order.py`.

## What goes wrong

*   **A renamed function drops off the list.** The linker ignores names it can't
    find, without a word. Static functions count too: the list goes by section
    name, such as `.text.draw_span`.
*   **Any change in size moves everything after it.** Functions nobody touched
    start to share cache sets.
*   **New functions are on no list**, so they land wherever the linker puts them.

It happened on 2026-12-24, with the display capture change. Two drawing
functions had been renamed, and both ports list them. The old names were put
back. Even then, kohjoh's old order missed 7 to 8% more in the cache model, for
about 0.7% more instructions. Its pictures were identical, so no picture test
would have shown it.

## In the engine

Keep the names of hot functions. If one has to be visible to another file, keep
the static function and add a small wrapper, as `kj_g2d_draw_span` does in
`src/graphics/g2d/g2d.c`. If a rename can't be avoided, say so in the commit
message.

## In a port

After `engine-sync`:

1.  Build, and look for listed names that the old program had and the new one
    lacks. Compare the `nm` output of both with the names in `hot_order.ld`.
2.  Record new traces with the L1 observer, on a build with the same link map.
    Use the field and a battle, and keep one run back for checking.
3.  Search for an order, and write it:

    ```sh
    python3 engine/tools/layout/hot_order.py search --map build/x.map \
        --train walk.trace battle.trace --check walk2.trace \
        --output tools/game/hot_order.ld
    ```

4.  Rebuild, check that the pictures are identical, and compare whole runs. The
    search's own replay is too hopeful: it once said 20% where whole runs said
    11%.

Train last, after the code has settled, because every later change undoes some
of it. A port can't use another port's list: fewer than half of the names in
kohjoh's and sinjoh's lists are shared.

The model ranks changes. It doesn't give milliseconds; only a console does.
