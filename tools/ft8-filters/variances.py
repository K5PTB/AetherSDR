"""Candidate variances between WSJT-X 3.0.2 and our FT8 window's decode filters.

Each one cites the WSJT-X file:line that makes the behaviour what it is, and is a predicate over (case, WSJT-X settings,
line, port verdict, window verdict, field).  The comparison fails on any difference no variance explains, and on a variance
that explains nothing.  CTX is filled in by compare.py: the frozen port module, cty and the worked-before log.
"""
import re

CTX = {}
MY_BASE = 'K1ABC'


class Variance:
    def __init__(self, id, title, ref, pred):
        self.id, self.title, self.ref, self.pred = id, title, ref, pred

    def applies(self, case, cfg, line, pr, o, field):
        return bool(self.pred(case, cfg, line, pr, o, field))


def _port():
    return CTX['port']


def _dec(line):
    return _port().DecodedText(line)


def _de(line):
    return _dec(line).de_call_and_grid()[0]


def _text(line):
    return line.replace('<', '').replace('>', '')


def v_hiscall_empty(case, cfg, line, pr, o, field):
    # WSJT-X appends m_hisCall to MyCall: with no DX Call it tests "K1ABC " anywhere in the line.
    return field == 'rx' and pr.rx and not o['rx'] and (MY_BASE + ' ') in _text(line)


def v_list_return(case, cfg, line, pr, o, field):
    # A black/white-list hit with neither Bypass nor "filters for Wait and Pounce only" executes `return`.
    if not pr.dropped:
        return False
    c = dict(cfg)
    c['filters_wp_only'] = True
    return not _port().process_decode(line, c, CTX['cty'], CTX['wb']).dropped


def v_list_columns(case, cfg, line, pr, o, field):
    # Without "calling station only" an entry is searched in the whole decoded line: UTC, report, DT, Hz included.
    if cfg['filters_for_word2']:
        return False
    for key in ('blacklist', 'whitelist', 'pass'):
        for e in cfg[key]:
            if e and e in line[:24] and e not in line[24:]:
                return True
    return False


def v_worked_base(case, cfg, line, pr, o, field):
    # Worked-before is an exact call match in WSJT-X, base-call (suffix-insensitive) here.
    if not (cfg['hide_b4'] or cfg['ignore_b4']) or field not in ('band', 'act', 'ignored'):
        return False
    de = _de(line)
    if '/' not in de:
        return False
    p = _port()
    mode = cfg['mode'] if cfg['highlight_by_mode'] else ''
    return (not CTX['wb'].call_worked(de, mode, cfg['band'])) and CTX['wb'].call_worked(p.base_callsign(de), mode, cfg['band'])


def v_by_mode(case, cfg, line, pr, o, field):
    # "Highlight by Mode": WSJT-X compares the log's MODE with FT8 exactly; the window uses the DATA group.
    if not (cfg['hide_b4'] or cfg['ignore_b4']) or not cfg['highlight_by_mode']:
        return False
    de = _de(line)
    wb = CTX['wb']
    return bool(de) and wb.call_worked(de, '', cfg['band']) and not wb.call_worked(de, 'FT8', cfg['band'])


def v_empty_de_ignore(case, cfg, line, pr, o, field):
    # ignoreList.contains(deCall + ",") with an empty deCall is contains(","): true for any non-empty Ignore List.
    return (cfg['hide_ignored'] or cfg['ignore_ignored']) and cfg['ignore_list'] and _de(line) == ''


def v_de_word(case, cfg, line, pr, o, field):
    # "CALL DE CALL": tokens_re's second word is "DE", which is what the filters look up as the sender.
    return _de(line) == 'DE' and (cfg['hide_continents'] or any(cfg['hide_territory'])
                                  or cfg['hide_b4'] or cfg['hide_ignored'])


def v_compound_entity(case, cfg, line, pr, o, field):
    # The entity of PJ4/W1XX is PJ4's (effective_prefix keeps the left part when the right is no longer).
    de = _de(line)
    if '/' not in de or de.endswith('/R') or not (cfg['hide_continents'] or any(cfg['hide_territory'])):
        return False
    p = _port()
    a, b = CTX['cty'].lookup(de), CTX['cty'].lookup(p.base_callsign(de))
    return (a.entity_name, a.continent) != (b.entity_name, b.continent)


def v_kg4(case, cfg, line, pr, o, field):
    # KG4xxx with 4 or 6 characters is mainland United States, not Guantanamo Bay.
    de = _de(line)
    return de.startswith('KG4') and len(de) not in (3, 5) and (cfg['hide_continents'] or any(cfg['hide_territory']))


def v_combined(case, cfg, line, pr, o, field):
    # "CALL1 RR73; CALL2 <CALL3> -12": the sender is CALL3 (the words after "; ").
    return ';' in line[24:] and (cfg['hide_continents'] or any(cfg['hide_territory']) or cfg['hide_b4'])


def v_free_text(case, cfg, line, pr, o, field):
    # Free text is cut into "calls" by tokens_re; HELLO WORLD looks up WORLD.
    de = _de(line)
    return bool(de) and de != 'DE' and not re.search(r'\d[A-Z]|[A-Z]\d', de) and (
        cfg['hide_continents'] or any(cfg['hide_territory']) or cfg['hide_b4'])


def v_slash_r(case, cfg, line, pr, o, field):
    # A call with /R: WSJT-X ignores the suffix (non_prefix_suffix); the window looks R up as a prefix (Russia).
    de = _de(line)
    return de.endswith('/R') and (cfg['hide_continents'] or any(cfg['hide_territory']))


def _not_rx(pred):
    return lambda case, cfg, line, pr, o, field: field in ('band', 'act', 'ignored') and pred(case, cfg, line, pr, o, field)


# V4, V8, V9, V12 FIXED 2026-12-11 (cty lookup and worked-before as WSJT-X, Paul): any return of them fails.
ALL = [
    Variance('V1', 'with no DX Call, "all messages for us" matches MyCall + space anywhere in the line (Rx Frequency)',
             'widgets/mainwindow.cpp:7344', v_hiscall_empty),
    Variance('V2', 'a hide/show-only list hit without Bypass or "Wait and Pounce only" is dropped from BOTH panes',
             'widgets/mainwindow.cpp:6522, 6551 (word 2), 6671, 6700 (anywhere)', v_list_return),
    Variance('V3', 'list entries are matched in the whole decoded line (time, report, DT, Hz), not the message alone',
             'widgets/mainwindow.cpp:6640-6657 (text = decodedtext.string(), :6415; the line starts with the time)', v_list_columns),
    Variance('V5', 'Highlight by Mode: exact FT8 mode in WSJT-X, the DATA group here',
             'logbook/logbook.cpp:35, logbook/WorkedBefore.cpp:584', _not_rx(v_by_mode)),
    Variance('V6', 'a message with no DE call (hash/one word) with a non-empty Ignore List matches "," and is hidden/ignored',
             'widgets/mainwindow.cpp:6803, 6814', _not_rx(v_empty_de_ignore)),
    Variance('V7', '"CALL DE CALL": WSJT-X takes "DE" as the sender for the continent/territory/log filters',
             'Decoder/decodedtext.cpp:222-232 (tokens_re word2)', _not_rx(v_de_word)),
    Variance('V10', 'combined "RR73; CALL <CALL>" messages: the sender is the word after "; "',
             'Decoder/decodedtext.cpp:222-228', _not_rx(v_combined)),
    Variance('V11', 'free text is looked up word by word as if it were calls',
             'Decoder/decodedtext.cpp:222-232', _not_rx(v_free_text)),
]
