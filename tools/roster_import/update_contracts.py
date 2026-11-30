"""Brings the contracts of a built roster's players up to date, leaving the rest of the roster as it is.

    python tools/roster_import/otc_contracts.py --pages tools/roster_import/data/otc \
        --out tools/roster_import/data/contracts.csv
    python tools/roster_import/update_contracts.py --roster hc27/ROSTER \
        --contracts tools/roster_import/data/contracts.csv

Every player on a team gets the contract the CSV has for him (found as import_roster.py finds it: by
name on his team, else by name alone, else by a first name that fits), with its cap number in each
season left. Players the CSV does not have keep the contract they have. Free agents are not touched.

Save the Over The Cap pages again first (see README.md): a team page shows what a player counts
against his team now. A player traded during the season counts only for what his new team pays him
this season, the rest (and the signing bonus still to come) being his old team's dead money, which
dead_money.py reads from the same pages. A copy of the roster is kept as <roster>.<date-time>.bak.
"""

import argparse
import datetime
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from import_roster import CONTRACT_FIELDS, Contracts, write_contract  # noqa: E402
from tdb import SaveFile  # noqa: E402


def cap_now(play, i):
    """A player's cap number this season (dollars)."""
    now = play.get(i, "PCON") - play.get(i, "PCYL")
    return (play.get(i, f"PSA{now}") + play.get(i, f"PSB{now}")) * 10000 if 0 <= now < 7 else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--roster", required=True)
    parser.add_argument("--contracts", required=True, help="otc_contracts.py's CSV")
    parser.add_argument("--dry-run", action="store_true", help="report the changes without writing the roster")
    args = parser.parse_args()

    save = SaveFile(args.roster)
    play, team = save.db.tables["PLAY"], save.db.tables["TEAM"]
    contracts = Contracts(args.contracts, team)
    names = {team.get(i, "TGID"): team.get(i, "TSNA") for i in range(team.count)}
    before, after = {}, {}
    changed, kept, unchanged = [], [], 0
    for i in range(play.count):
        t = play.get(i, "TGID")
        if not 1 <= t <= 32:
            continue
        first, last = play.get(i, "PFNA"), play.get(i, "PLNA")
        was = cap_now(play, i)
        old = {f: play.get(i, f) for f in CONTRACT_FIELDS}
        before[t] = before.get(t, 0) + was
        deal = contracts.find(first, last, t)
        if deal is None:
            kept.append((was, f"{first} {last}", names[t]))
        else:
            write_contract(play, i, deal)
            if {f: play.get(i, f) for f in CONTRACT_FIELDS} != old:
                changed.append((cap_now(play, i) - was, f"{first} {last}", names[t], was, cap_now(play, i)))
            else:
                unchanged += 1
        after[t] = after.get(t, 0) + cap_now(play, i)

    print(f"{len(changed)} contracts changed, {unchanged} already current, {len(kept)} players not in the CSV kept theirs")
    for delta, name, team_name, was, now in sorted(changed, key=lambda c: -abs(c[0]))[:30]:
        print(f"  {name:28s} {team_name:4s} this season ${was / 1e6:6.2f}M -> ${now / 1e6:6.2f}M")
    if kept:
        print("not in the CSV (contract kept): " + ", ".join(f"{n} ({t})" for _, n, t in sorted(kept, reverse=True)[:40]))
    print("team cap numbers this season ($M, before -> after):")
    print("  " + "  ".join(f"{names[t]} {before[t] / 1e6:.1f}->{after[t] / 1e6:.1f}" for t in sorted(before)))
    if args.dry_run:
        return
    backup = f"{args.roster}.{datetime.datetime.now():%Y%m%d-%H%M%S}.bak"
    shutil.copyfile(args.roster, backup)
    save.fix_checksums()
    save.save(args.roster)
    print(f"{args.roster} written ({backup} kept)")


if __name__ == "__main__":
    main()
