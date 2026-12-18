# Timer change: send a level counter to the pods

For: `poker-clock-with-remotes` (MAX72XX-LED-Poker-Blind-Timer), `src/poker.ino`.
Requested by the BLING pod firmware. The pod already understands this field;
older pods ignore the extra bytes, so it's safe to roll out on its own.

## Why

The pods animate a blind change only when the amounts change. Past level 16
the timer stays on 10K/20K (`if (blind_level < 16) blind_level++;`), so the
10-minute re-expiries look identical to the 5-second resend and the pods
can't tell a new level started. A counter that goes up on *every* advance,
even when capped, lets them play a (random) scene for those levels.

## Change (4 edits)

### 1. Extend the struct (~line 79)

```cpp
typedef struct msg
{
  int small;
  int big;
  bool paused;
  bool reset;   // true for one message right before the timer restarts itself
  uint8_t reserved[2]; // explicit padding, keep zero
  uint32_t level;      // advance counter: +1 on every level advance, even past the last level
} msg;
```

The layout must be exactly this (16 bytes): the pod checks the length and
only trusts `level` when all 16 bytes arrive. `blindData` is a global, so
`reserved` is already zero.

### 2. Add a counter next to `blind_level` (~line 46)

```cpp
int blind_level = 1;
uint32_t levelCounter = 0; // bumps on every advance, unlike blind_level which caps at 16
```

No reset code is needed: the triple-click/hold "reset" does `ESP.restart()`,
which starts it at 0 again.

### 3. Bump it at all three advance sites, OUTSIDE the cap check

Pod command `CMD_ADVANCE_BLIND` (~line 137), button double-click (~line 233),
and the timer running out (~line 419):

```cpp
    if (blind_level < 16)
      blind_level++;
    levelCounter++;   // <- add this line, not inside the if
```

### 4. Send it in `sendBlinds()` (~line 161)

```cpp
  blindData.small = blinds[blind_level].small;
  blindData.big = blinds[blind_level].big;
  blindData.paused = paused;
  blindData.level = levelCounter;   // <- add
```

## Check

- Build and flash the timer.
- Let it reach 10K/20K (or double-click to it), then double-click again: the
  BLING pod should play an arcade scene although the amounts didn't change.
- The 5-second resends must stay quiet (same counter, same amounts).
