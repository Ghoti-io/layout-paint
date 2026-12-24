"""make.py [ENTRIES]: write index.html beside this file, a telephone book of so many entries (3600 without a number).

Every name, street and trade is invented here, and every number is one that the numbering plan of the United Kingdom keeps for fiction
(0113 496 0xxx, 0114 496 0xxx, 0191 498 0xxx and 01632 960xxx), so that it reaches nobody. The same number of entries gives the same book.
"""
import html
import os
import random
import sys

FIRST = 'Ab Ack Al Ash Bar Beck Bram Brod Cal Clay Cor Crom Dal Den Dray Dun East El Ethers Fair Fen Fern Gar Gol Green Hal Haw Hey Hol Ing Ives ' \
        'Jar Jes Kel Kirk Lang Lin Lock Mar Mel Mil Mor New Nor Oak Ol Or Pem Pick Quar Quen Rad Raw Red Sal Sel Shel Stan Thorn Til Tun Ul ' \
        'Under Var Ven Wad West Whit Wood Yar York Zel'.split()
LAST = 'borough by combe cott den field ford gate ham hurst ley low man more ridge shaw stead ston ter thwaite ton wick wood worth'.split()
STREET = 'Abbey Alder Barn Beacon Bridge Canal Castle Cherry Church Cooper Dyer Elm Ferry Forge Garden Glebe Harbour High Hill Kiln Lime Mill ' \
         'Moor Orchard Park Priory Quarry Queen River Rope School Smithy Station Tanner Vicarage Water Weaver Well Wharf'.split()
KIND = 'St St Rd Rd Rd La La Cl Ave Dr Ter Gdns Cres'.split()
PLACE = ['Aldmoor', 'Brackenby', 'Coldwell', 'Dunstow', 'Eastering', 'Fallowby', 'Garthwick', 'Holmsea', 'Inglewick', 'Netherby', 'Overthwaite']
TRADE = [('& Son, bakers', ['Shop', 'Bakehouse']), ('Motors', ['Sales', 'Service and parts', 'Breakdowns, day and night']),
         ('& Co., solicitors', ['Conveyancing', 'Wills and probate']), ('Joinery', []), ('Dental Practice', ['Appointments', 'Emergencies']),
         ('Electrical', []), ('Garden Centre', ['Shop', 'Tea room', 'Landscaping']), ('Plumbing & Heating', []), ('Books', []),
         ('Veterinary Surgery', ['Small animals', 'Farm visits', 'Out of hours']), ('Primary School', ['Office', 'Kitchen']), ('Hotel', ['Reservations', 'Restaurant'])]
NOTICE = [('Boiler gone cold?', 'Repairs the same day, and a price before we begin.'), ('Pianos tuned', 'Uprights and grands. Thirty years in the district.'),
          ('Chimneys swept', 'Brush and vacuum. No dust, no fuss.'), ('Keys cut while you wait', 'Locks fitted, doors opened.'),
          ('Shoes mended', 'Leather soles, zips and straps.'), ('Trees felled', 'Hedges, stumps and storm damage. Insured.')]
WIDE = {'E': ('The Ferry Boat Inn', 'Rooms by the water. Lunch and supper every day; music on Fridays.', 'Harbour Rd, Holmsea'),
        'M': ('Netherby Removals', 'One chair or a whole house, across the street or across the country. Storage by the week.', 'Station Rd, Netherby'),
        'T': ('Coldwell Building Supplies', 'Timber, brick, slate, sand and lime. We deliver on the day you ask for.', 'Kiln La, Coldwell')}


def main():
    count = int(sys.argv[1]) if len(sys.argv) > 1 else 3600
    r = random.Random(1876)
    esc = html.escape
    numbers = [area + '%03d' % n for area in ('0113 496 0', '0114 496 0', '0191 498 0', '01632 960') for n in range(1000)]
    r.shuffle(numbers)
    taken = iter(numbers * (1 + count // 2000))
    names = sorted({a + b for a in FIRST for b in LAST if a[-1] != b[0]})
    common = [r.choice([1, 1, 1, 2, 2, 3, 5, 9]) for _ in names]

    def address():
        a = '%d %s %s' % (r.randint(1, 180), r.choice(STREET), r.choice(KIND))
        return a + ', ' + r.choice(PLACE) if r.random() < .55 else a

    def line(cls, who, number, extra=''):
        return '<p class="%s"%s><span class="lead"></span><span class="who"><span>%s</span></span><span class="nr">%s</span></p>' % (cls, extra, who, number)

    book = []
    for name in r.choices(names, common, k=count):
        if r.random() < .06:
            trade, parts = r.choice(TRADE)
            book.append((name, 1, name + ' ' + trade, address(), parts))
        else:
            initials = '.'.join(r.choice('ABCDEFGHJKLMNPRSTW') for _ in range(r.choice([1, 1, 2]))) + '.'
            book.append((name, 0, initials, address(), []))
    book.sort(key=lambda e: e[:4])

    out, letter, since = [], '', 0
    for k, (name, firm, rest, where, parts) in enumerate(book):
        if name[0] != letter:
            letter = name[0]
            if out:
                out.append('</div>')
            if letter in WIDE:
                t, text, place = WIDE[letter]
                out.append('<aside class="wide" id="wide-%s"><h2>%s</h2><p>%s</p><p class="at">%s <b>%s</b></p></aside>' % (letter, t, text, place, next(taken)))
            out.append('<div class="letter"><h2 id="%s">%s</h2>' % (letter, letter))
        since += 1
        key = ' id="e%d" data-name="%s"' % (k, esc(name))
        if firm:
            head = '<b>%s</b> %s' % (esc(rest), esc(where))
            if parts:
                rows = [line('part', esc(p), next(taken)) for p in parts]
                out.append('<div class="firm"%s><p class="name">%s</p>%s</div>' % (key, head, ''.join(rows)))
            else:
                out.append(line('e', head, next(taken), key))
        else:
            out.append(line('e', '%s %s %s' % (esc(name), rest, esc(where)), next(taken), key))
        if since > 170:
            since = 0
            t, text = NOTICE[(k // 170) % len(NOTICE)]
            out.append('<aside class="box"><h3>%s</h3><p>%s</p><p class="call">%s</p></aside>' % (t, text, next(taken)))
    out.append('</div>')

    page = ('<!DOCTYPE html>\n<html lang="en-GB">\n<head>\n<meta charset="utf-8">\n<title>Aldmoor and District</title>\n'
            '<link rel="stylesheet" href="../../fonts.css">\n<link rel="stylesheet" href="style.css">\n</head>\n<body>\n'
            '<header id="top"><h1>Aldmoor <span>and District</span></h1><p>Names, addresses and numbers of subscribers, A to Z</p></header>\n<main>\n'
            + '\n'.join(out) + '\n</main>\n</body>\n</html>\n')
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'index.html'), 'w', encoding='utf-8') as f:
        f.write(page)


main()
