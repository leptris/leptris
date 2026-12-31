#!/usr/bin/env python3
"""Generate the simdxml-shaped XML fixtures for bench_simdxml.

The shapes mirror the workloads published by simdxml
(github.com/simdxml/simdxml, testdata/gen_bench_data.py and the
real-world corpora it benchmarks): attribute-heavy records, a patent
corpus, text-heavy chapters, a small SVG, plus synthetic PubMed- and
DBLP-shaped files for the large-file rows.

All generators are deterministic (fixed seed) so every run measures the
same bytes. Files land in OUTDIR (default: ./data next to this script).

Usage: gen_shapes.py [OUTDIR] [--no-large]
  --no-large   skip the 195 MB PubMed-like and DBLP-like files
"""
import os
import random
import string
import sys

SEED = 42


def random_text(rng, n):
    return ''.join(rng.choices(string.ascii_lowercase + ' ', k=n))


def gen_attrheavy(rng, target_bytes):
    """<data> of self-closing <record id=.. a0=.. a7=..> (8 x 10-char attrs)."""
    parts = ['<?xml version="1.0"?>\n<data>\n']
    size = sum(len(p) for p in parts)
    i = 0
    while size < target_bytes:
        i += 1
        attrs = ' '.join('a%d="%s"' % (j, random_text(rng, 10)) for j in range(8))
        line = '  <record id="%d" %s/>\n' % (i, attrs)
        parts.append(line)
        size += len(line)
    parts.append('</data>\n')
    return ''.join(parts)


def gen_patent(rng, target_bytes):
    """<corpus> of <patent> with title/abstract/description/claims/citations."""
    parts = []
    size = 100
    i = 0
    while size < target_bytes:
        i += 1
        nclaims = rng.randint(3, 11)
        claims = '\n'.join(
            '    <claim num="%d" type="%s">A method comprising step %d of processing '
            'data through a neural network layer with %d parameters and backpropagation.'
            '</claim>' % (j, 'independent' if j == 1 else 'dependent', j,
                         rng.randint(10, 1000))
            for j in range(1, nclaims + 1))
        patent = (
            '  <patent id="US%08dB2" country="US">\n'
            '    <title>Method for %s</title>\n'
            '    <abstract>%s</abstract>\n'
            '    <description>\n'
            '      <p>%s</p>\n      <p>%s</p>\n      <p>%s</p>\n'
            '    </description>\n'
            '    <claims>\n%s\n    </claims>\n'
            '    <citations>\n'
            '      <ref country="US" num="%d" kind="A"/>\n'
            '      <ref country="EP" num="%d" kind="A1"/>\n'
            '    </citations>\n'
            '  </patent>\n' % (
                i, random_text(rng, 30), random_text(rng, 200),
                random_text(rng, 500), random_text(rng, 500),
                random_text(rng, 500), claims,
                rng.randint(5000000, 9999999), rng.randint(1000000, 3999999)))
        parts.append(patent)
        size += len(patent)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n<corpus>\n'
            + ''.join(parts) + '</corpus>\n')


def gen_textheavy(rng, target_bytes):
    """<book> of chapters with 10 x 1000-char paragraphs each."""
    parts = ['<?xml version="1.0"?>\n<book>\n']
    size = sum(len(p) for p in parts)
    ch = 0
    while size < target_bytes:
        ch += 1
        paras = '\n'.join('    <p>%s</p>' % random_text(rng, 1000)
                          for _ in range(10))
        block = ('  <chapter num="%d">\n    <title>Chapter %d</title>\n%s\n'
                 '  </chapter>\n' % (ch, ch, paras))
        parts.append(block)
        size += len(block)
    parts.append('</book>\n')
    return ''.join(parts)


def gen_pubmed_like(rng, target_bytes):
    """<PubmedArticleSet> with realistic-size PubmedArticle records.

    Shaped after the PubMed baseline XML simdxml benchmarks (195 MB,
    ~30K articles): MedlineCitation with Article/Journal/AuthorList/
    Abstract/MeshHeadingList + PubmedData. Plain ASCII text (no named
    entities, no DOCTYPE) so every tool parses it without a DTD load.
    """
    words = ['alpha', 'beta', 'gamma', 'delta', 'cell', 'protein', 'study',
             'patient', 'result', 'method', 'clinical', 'analysis']
    parts = ['<?xml version="1.0" encoding="UTF-8"?>\n<PubmedArticleSet>\n']
    size = sum(len(p) for p in parts)
    pmid = 40000000
    while size < target_bytes:
        pmid += 1
        n_auth = rng.randint(2, 8)
        n_mesh = rng.randint(6, 14)
        authors = ''.join(
            '<Author ValidYN="Y"><LastName>%s%d</LastName><ForeName>%s</ForeName>'
            '<Initials>%s</Initials><AffiliationInfo><Affiliation>Department of %s, '
            'University of %s</Affiliation></AffiliationInfo></Author>' % (
                rng.choice(['Smith', 'Chen', 'Garcia', 'Patel', 'Kim', 'Muller']),
                rng.randint(1, 999), rng.choice(['John', 'Maria', 'Wei', 'Ana']),
                rng.choice(['J', 'M', 'W', 'A']), rng.choice(words), rng.choice(words))
            for _ in range(n_auth))
        mesh = ''.join(
            '<MeshHeading><DescriptorName UI="D%06d" MajorTopicYN="%s">%s</DescriptorName>'
            '<QualifierName UI="Q%06d" MajorTopicYN="N">%s</QualifierName></MeshHeading>' % (
                rng.randint(1, 999999), 'Y' if j == 0 else 'N',
                rng.choice(['Humans', 'Female', 'Male', 'Adult', 'Middle Aged',
                            'Animals', 'Mice', 'Treatment Outcome', 'Risk Factors',
                            'Prognosis', 'Biomarkers', 'Signal Transduction']),
                rng.randint(1, 9999), rng.choice(['analysis', 'therapy', 'genetics', 'blood']))
            for j in range(n_mesh))
        abs_paras = ''.join(
            '<AbstractText Label="%s" NlmCategory="%s">%s</AbstractText>' % (
                l, c, ' '.join(rng.choice(words) for _ in range(60)))
            for l, c in (('BACKGROUND', 'BACKGROUND'), ('METHODS', 'METHODS'),
                         ('RESULTS', 'RESULTS'), ('CONCLUSIONS', 'CONCLUSIONS')))
        art = (
            '  <PubmedArticle>\n'
            '    <MedlineCitation Status="MEDLINE" Owner="NLM">\n'
            '      <PMID Version="1">%d</PMID>\n'
            '      <Article PubModel="Print">\n'
            '        <Journal><ISSN IssnType="Electronic">%04d-%04d</ISSN>'
            '<JournalIssue CitedMedium="Internet"><Volume>%d</Volume>'
            '<Issue>%d</Issue><PubDate><Year>2026</Year><Month>%02d</Month>'
            '</PubDate></JournalIssue><Title>Journal of %s Research</Title>'
            '<ISOAbbreviation>J %s Res</ISOAbbreviation></Journal>\n'
            '        <ArticleTitle>%s</ArticleTitle>\n'
            '        <Pagination><MedlinePgn>%d-%d</MedlinePgn></Pagination>\n'
            '        <Abstract>%s</Abstract>\n'
            '        <AuthorList CompleteYN="Y">%s</AuthorList>\n'
            '        <Language>eng</Language>\n'
            '        <PublicationTypeList><PublicationType UI="D016428">Journal Article'
            '</PublicationType></PublicationTypeList>\n'
            '      </Article>\n'
            '      <MeshHeadingList>%s</MeshHeadingList>\n'
            '    </MedlineCitation>\n'
            '    <PubmedData><History><PubMedPubDate PubStatus="pubmed">'
            '<Year>2026</Year><Month>%02d</Month><Day>%02d</Day></PubMedPubDate>'
            '</History><ArticleIdList><ArticleId IdType="pubmed">%d</ArticleId>'
            '<ArticleId IdType="doi">10.1000/j.%s.2026.%d</ArticleId></ArticleIdList>'
            '</PubmedData>\n'
            '  </PubmedArticle>\n' % (
                pmid, rng.randint(1000, 9999), rng.randint(100, 999),
                rng.randint(1, 60), rng.randint(1, 12), rng.randint(1, 12),
                rng.choice(words), rng.choice(words),
                ' '.join(rng.choice(words) for _ in range(18)),
                rng.randint(1, 200), rng.randint(201, 400),
                abs_paras, authors, mesh,
                rng.randint(1, 12), rng.randint(1, 28), pmid,
                rng.choice(words), rng.randint(1, 99999)))
        parts.append(art)
        size += len(art)
    parts.append('</PubmedArticleSet>\n')
    return ''.join(parts)


def gen_dblp_like(rng, target_bytes):
    """<dblp> of <article key=.. mdate=..> records (author/title/year/venue)."""
    words = ['logic', 'graphs', 'learning', 'systems', 'xml', 'queries',
             'data', 'networks', 'security', 'types', 'proofs', 'models']
    parts = ['<?xml version="1.0" encoding="UTF-8"?>\n<dblp>\n']
    size = sum(len(p) for p in parts)
    i = 0
    while size < target_bytes:
        i += 1
        n_auth = rng.randint(1, 4)
        authors = ''.join('<author>%s %d</author>' % (
            rng.choice(['A', 'B', 'C', 'D', 'E', 'F']), rng.randint(1, 9999))
            for _ in range(n_auth))
        rec = (
            '<article key="journals/%s/%s%d" mdate="2026-%02d-%02d">'
            '%s<title>%s</title><pages>%d--%d</pages><year>2026</year>'
            '<volume>%d</volume><journal>%s</journal><number>%d</number>'
            '<ee>https://doi.org/10.1000/%s.%d</ee></article>\n' % (
                rng.choice(['tods', 'tcs', 'infocom', 'sigmod', 'vldb', 'icse']),
                rng.choice(words), i, rng.randint(1, 12), rng.randint(1, 28),
                authors,
                ' '.join(rng.choice(words) for _ in range(rng.randint(4, 9))),
                rng.randint(1, 500), rng.randint(501, 900), rng.randint(1, 99),
                rng.choice(words), rng.randint(1, 12), rng.choice(words),
                rng.randint(1, 99999)))
        parts.append(rec)
        size += len(rec)
    parts.append('</dblp>\n')
    return ''.join(parts)


def gen_tiger_like(rng, target_bytes):
    """An SVG-shaped document (~69 KB): svg/g groups with <path> children
    carrying d/fill/stroke/transform attributes — the attribute-dense
    small-file shape (simdxml's tiger.svg is 68.6 KB)."""
    out = ['<?xml version="1.0" encoding="UTF-8"?>\n'
           '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 900 900" '
           'width="900" height="900" version="1.1">\n']
    size = sum(len(p) for p in out)
    gid = 0
    pid = 0
    while size < target_bytes:
        gid += 1
        head = (' <g id="g%d" fill="%s" stroke="%s" stroke-width="0.%d" '
                'transform="matrix(%d.%04d,0,0,%d.%04d,%d.%03d,%d.%03d)">\n' % (
                    gid, rng.choice(['#fff', '#000', '#f00', '#0a0', 'none']),
                    rng.choice(['#000', '#333', 'none']), rng.randint(1, 9),
                    rng.randint(0, 2), rng.randint(0, 9999),
                    rng.randint(0, 2), rng.randint(0, 9999),
                    rng.randint(0, 500), rng.randint(0, 999),
                    rng.randint(0, 500), rng.randint(0, 999)))
        out.append(head)
        size += len(head)
        for _ in range(rng.randint(3, 8)):
            pid += 1
            nums = [str(rng.randint(0, 900)) for _ in range(24)]
            d = []
            for k in range(0, 24, 2):
                d.append('%s %s,%s' % (rng.choice(['M', 'L', 'C', 'c', 'l']),
                                       nums[k], nums[k + 1]))
            path = ('  <path id="p%d" d="%s" fill-rule="%s" opacity="0.%d"/>\n' % (
                pid, ' '.join(d), rng.choice(['nonzero', 'evenodd']),
                rng.randint(1, 9)))
            out.append(path)
            size += len(path)
        out.append(' </g>\n')
        size += 5
    out.append('</svg>\n')
    return ''.join(out)


SHAPES = [
    # name, generator, target bytes
    ('tiger_69kb.svg', gen_tiger_like, 69 * 1024),
    ('patent_1mb.xml', gen_patent, 1 * 1024 * 1024),
    ('patent_10mb.xml', gen_patent, 10 * 1024 * 1024),
    ('attrheavy_1mb.xml', gen_attrheavy, 1 * 1024 * 1024),
    ('attrheavy_10mb.xml', gen_attrheavy, 10 * 1024 * 1024),
    ('textheavy_1mb.xml', gen_textheavy, 1 * 1024 * 1024),
    ('pubmed_like_195mb.xml', gen_pubmed_like, 195 * 1024 * 1024),
    ('dblp_like_256mb.xml', gen_dblp_like, 256 * 1024 * 1024),
]
LARGE = {'pubmed_like_195mb.xml', 'dblp_like_256mb.xml'}


def main(argv):
    outdir = argv[1] if len(argv) > 1 and not argv[1].startswith('--') else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'data')
    no_large = '--no-large' in argv
    os.makedirs(outdir, exist_ok=True)
    for name, gen, target in SHAPES:
        if no_large and name in LARGE:
            continue
        path = os.path.join(outdir, name)
        if os.path.exists(path):
            print('exists  %-26s %10d bytes' % (name, os.path.getsize(path)))
            continue
        rng = random.Random(SEED + len(name))
        data = gen(rng, target)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(data)
        print('wrote   %-26s %10d bytes' % (name, os.path.getsize(path)))
    print('fixtures in', outdir)


if __name__ == '__main__':
    main(sys.argv)
