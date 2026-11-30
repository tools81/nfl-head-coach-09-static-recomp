"""Each team's dead money (the cap charges of players it has released or traded), for HC27 careers.

    python tools/roster_import/dead_money.py --pages tools/roster_import/data/otc \
        --roster hc27/ROSTER --out hc27/dead_money.txt

--pages is the folder of Over The Cap team pages otc_contracts.py reads (overthecap.com/salary-cap/<team>,
saved as e.g. chicago-bears.html). Each season on a page lists the team's dead money, with its total;
this takes the totals of the first two seasons the pages show (the career's season and the next).

A real team's cap for the first season is the league's (league_salaries.py's CAP) plus what it carried
over from the season before: the page's cap space and total cap liabilities (dead money included) add
up to more than the league's cap. The game has one cap for every team, so the carryover is taken off
that season's dead money instead, never below nothing (a team whose cap is below the league's has the
difference added). A team's cap room is then what it really has, unless it carried over more than its
dead money.

The game keeps a team's salary cap penalties in a career for those two seasons (TEAM_CURRSALCAPPENALTY
and TEAM_NEXTSALCAPPENALTY, in units of $10,000), and adds to them when a team releases a player. A
career starts with none: the roster has no such fields. HC27 adds these amounts to them when a career is
first saved (src/common/draft_picks.cpp). Dead money in later seasons is not kept.
"""

import argparse
import html
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from import_roster import NICKNAMES, name_key  # noqa: E402
from league_salaries import CAP  # noqa: E402
from otc_contracts import PLAYER, money  # noqa: E402
from tdb import SaveFile  # noqa: E402


def dead_money(path, kept=lambda name: False):
    """{season: total dead money (dollars)} from a team's salary cap page, and the players left out:
    those `kept(name)` says the roster still has on the team (released or traded since it was made:
    they count against the team as players, with their contracts)."""
    text = open(path, encoding="utf-8").read()
    marks = [(m.start(), int(m.group(1))) for m in re.finditer(r'id="y(20\d\d)"', text)]
    totals, left_out = {}, []
    for (start, season), (end, _) in zip(marks, marks[1:] + [(len(text), 0)]):
        section = text[start:end]
        after = 0
        totals.setdefault(season, 0)
        for table in re.finditer(r'<table class="salary-cap-table ([^"]+)">(.*?)</table>', section, re.S):
            heading = re.sub(r"<[^>]+>", " ", section[after:table.start()])
            after = table.end()
            if table.group(1) == "contracted-players" or "Dead Money" not in heading:
                continue
            # The page lists the charges of $100,000 and more; its total counts all of them.
            listed, skipped, total = 0, 0, None
            for row in re.findall(r"<tr.*?</tr>", table.group(2), re.S):
                amounts = re.findall(r"-?\$[\d,]+", row)
                if not amounts:
                    continue
                amount = money(amounts[-1])
                if "TOTAL" in row:
                    total = amount
                    continue
                listed += amount
                player = PLAYER.search(row)
                name = html.unescape(player.group(2)).strip() if player else ""
                if name and kept(name):
                    left_out.append((season, name, amount))
                    skipped += amount
            totals[season] += (listed if total is None else total) - skipped
    return totals, left_out


def roster_players(save):
    """Team id -> a test of whether a name is one of the team's players in the roster: the same name, a
    name the roster cut short, or the same last name with a short or nickname first name (Cam and
    Cameron; not just the same initial, which would take one Williams for another)."""
    play = save.db.tables["PLAY"]
    keys = {}
    for i in range(play.count):
        t = play.get(i, "TGID")
        if 1 <= t <= 32:
            keys.setdefault(t, []).append(name_key(f"{play.get(i, 'PFNA')} {play.get(i, 'PLNA')}"))

    def test(team_id):
        def kept(name):
            key = name_key(name)
            for k in keys.get(team_id, ()):
                if k == key or (len(k) >= 8 and key.startswith(k)):
                    return True
                a, b = k.split(), key.split()
                if len(a) >= 2 and len(b) >= 2 and a[-1] == b[-1] and (
                        a[0].startswith(b[0]) or b[0].startswith(a[0]) or NICKNAMES.get(a[0]) == b[0] or NICKNAMES.get(b[0]) == a[0]):
                    return True
            return False
        return kept
    return test


def cap_figures(path, season):
    """A team's cap space and total cap liabilities (dead money included) in `season` (dollars)."""
    text = open(path, encoding="utf-8").read()
    start = text.index(f'id="y{season}"')
    end = text.find('id="y', start + 1)
    section = re.sub(r"\s+", " ", re.sub(r"<[^>]+>", " | ", text[start:end if end > 0 else len(text)]))
    values = []
    for label in ("Cap Space", "Total Cap Liabilities"):
        found = re.search(re.escape(label) + r"[ |:]*(-?\$-?[\d,]{4,})", section)
        if not found:
            sys.exit(f"{path}: no {label} for {season}")
        values.append(money(found.group(1)) * (-1 if "-" in found.group(1) else 1))
    return values


COUNTED = 53  # the game's team salary (TEAM_SALARY) is its 53 largest cap numbers


def roster_caps(save):
    """Team id -> what the game counts of its players' cap numbers this season (dollars): the 53 largest.
    (A career fills each team up to 75 players for the preseason with players of the smallest salaries.)"""
    play = save.db.tables["PLAY"]
    numbers = {}
    for i in range(play.count):
        t = play.get(i, "TGID")
        now = play.get(i, "PCON") - play.get(i, "PCYL")
        if 1 <= t <= 32 and 0 <= now < 7:
            numbers.setdefault(t, []).append((play.get(i, f"PSA{now}") + play.get(i, f"PSB{now}")) * 10000)
    return {t: sum(sorted(v, reverse=True)[:COUNTED]) for t, v in numbers.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pages", required=True, help="folder of saved overthecap.com team pages")
    parser.add_argument("--roster", required=True, help="the HC27 roster, its contracts up to date (update_contracts.py)")
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    save = SaveFile(args.roster)
    team = save.db.tables["TEAM"]
    ids = {team.get(i, "TDNA").lower(): team.get(i, "TGID") for i in range(team.count) if team.get(i, "TGID") <= 32}
    on_team = roster_players(save)
    caps = roster_caps(save)
    rows, left_out = [], []
    for page in sorted(os.listdir(args.pages)):
        if page == "contracts.html" or not page.endswith(".html"):
            continue
        nickname = os.path.splitext(page)[0].split("-")[-1]
        if nickname not in ids:
            sys.exit(f"{page}: no team {nickname} in the roster")
        t = ids[nickname]
        totals, players = dead_money(os.path.join(args.pages, page), on_team(t))
        left_out += [(nickname, *p) for p in players]
        seasons = sorted(totals)[:2]
        if len(seasons) < 2:
            sys.exit(f"{page}: fewer than two seasons")
        space, liabilities = cap_figures(os.path.join(args.pages, page), seasons[0])
        carried = space + liabilities - CAP
        # This season: what the team really has charged against it, less its carryover, beyond what the
        # roster's players count: its cap room is then the real one.
        now = max(0, CAP - space - caps.get(t, 0))
        others = liabilities - totals[seasons[0]] - caps.get(t, 0)
        rows.append((t, nickname, seasons, [now, totals[seasons[1]]], totals[seasons[0]], carried, others, space))
    if len(rows) != 32:
        sys.exit(f"{len(rows)} team pages, not 32")
    seasons = rows[0][2]
    with open(args.out, "w", encoding="utf-8", newline="\n") as out:
        out.write("# Cap charges HC27 adds to each team's salary cap penalties when a career is first saved\n")
        out.write(f"# (tools/roster_import/dead_money.py, from overthecap.com), in dollars: team id; {seasons[0]}'s penalty as\n")
        out.write("# the roster has it (dead money and the charges of players the roster does not have, less the cap the\n")
        out.write(f"# team carried over); {seasons[1]}'s (dead money); and all the team has charged against it in {seasons[0]}\n")
        out.write("# (the league's cap less the team's real cap space), from which HC27 works out this season's penalty\n")
        out.write("# with the team salary the career starts with.\n")
        for t, nickname, _, amounts, dead, carried, others, space in sorted(rows):
            out.write(f"{t} {amounts[0]} {amounts[1]} {CAP - space}  # {nickname}: {dead} dead, {others} other, "
                      f"{carried} carried over, {space} cap space\n")
    print(f"{len(rows)} teams: {seasons[0]} ${sum(r[3][0] for r in rows):,} (dead money ${sum(r[4] for r in rows):,}, "
          f"other ${sum(r[6] for r in rows):,}, carryover ${sum(r[5] for r in rows):,}), "
          f"{seasons[1]} ${sum(r[3][1] for r in rows):,}; written to {args.out}")
    short = [(n, space - (CAP - caps.get(t, 0) - amounts[0])) for t, n, _, amounts, _, _, _, space in rows if amounts[0] == 0]
    if short:
        print("cap room below the real one (more carried over than charged): " +
              ", ".join(f"{n} ${d / 1e6:.2f}M" for n, d in short))
    if left_out:
        print("dead money left out (players still on the team in the roster): " + ", ".join(
            f"{name} ({nickname} {season} ${amount / 1e6:.2f}M)" for nickname, season, name, amount in left_out))


if __name__ == "__main__":
    main()
