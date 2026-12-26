# Documents of kinds that people print

Each directory holds one document, set as a printer of such a thing would set it: `index.html`, `style.css`, and `SOURCE`, which names where its
text comes from. Every text is in the public domain or was written for this directory. `../documents.tsv` says in which media and sizes each is
drawn, which feature a browser lacks (`lacks`), and which features the engine does not have yet (`waits`). What needs such a feature stands
between marks with the feature's name, and is cut out before the document is drawn. The same marks cut from a page what a
browser of `lacks` does not have:

    /*[footnotes*/ ... /*footnotes]*/          in a style sheet
    <!--[footnotes--> ... <!--footnotes]-->    in a page

A directory with a `make.py` has no page of its own: the script writes `index.html` beside itself, the same one each time.

What each is there to show:

**bible.** Two columns over many pages, balanced where a book ends; a chapter's number as high as two lines; raised numbers that do not move their
lines; poetry with hanging indents; references between the columns, level with their verse and on the side of its column, found with an anchor;
Hebrew with its points and accents, and polytonic Greek; justified text in a narrow measure; in print, notes at the foot of the page and the first and
the last verse of the page in its header.

**hamlet.** Verse that keeps its lines beside prose that is filled; a verse too long for the page turned over with an indent; a verse that two speakers
share, the second beginning where the first ends; speakers in small capitals who are never left alone at the foot of a page; every fifth verse
numbered by a counter; directions at the right edge; persons joined by a brace; margins that change sides. On the screen the glosses stand beside
their verse; in print they are at the foot of the page, and the act and the scene are in the header.

**directory.** A telephone book of 3600 entries in four narrow columns with rules between them; dots that lead from the end of an entry's last line to
the number, for entries of one line and of two; firms with several numbers, and boxed notices, that stay whole; notices as wide as the page, above
which the columns are balanced. It is the long document: `make.py ENTRIES` writes one of any length, for measures of time and memory. The first and
the last name of each page are in its header. Waiting: notices of two columns' width at the foot of a page.

**menu.** One sheet folded twice, with three panels on each side and nothing outside the page area: dots that lead to the prices; headings between
rules that take what room the words leave; a frame of three lines with its corners cut in; text that goes round the outline of a pear; ornaments
drawn as SVG; panels whose parts are spread over their height; old-style figures and small capitals.

**textbook.** A chapter of mathematics: formulas in the text and by themselves, those with a number centered as if it were not there; theorems in boxes
that stay whole and proofs that go on over the page; an initial three lines high; notes in the margin beside their line; figures with captions;
exercises in two columns; a contents and an index, which in print name the pages, as "on page" does in the text.

**report.** An annual report: a cover without margins, on a page of its own name; figures between and beside the text; a table over two pages whose
head of two rows is repeated; one page turned sideways among upright ones; numbered headings; the number of pages at the foot.

**invoice.** A list that goes on over the page with its head, rows that stay whole, the sums and the regards kept together, an address where the window
of the envelope is, and a slip to cut off.

**newsletter.** One sheet printed on both sides: a lead in columns beside a rail, an initial, a quotation set into a column, a heading over three
columns, text along a round picture, a turned box, a puzzle, and small notices.

**article.** A paper in two justified columns under a title and an abstract over both, with a table over both columns in the middle of a page, a figure,
references that hang, pages that count from 113, and in print notes at the foot.
