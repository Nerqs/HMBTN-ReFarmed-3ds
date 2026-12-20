"""The bottom screen's text in one language -> a C header (build/3ds/obj/ui_text.h) and the
title's description (build/3ds/ui_lang.mk).

    python 3ds/lang/make_text.py <language> <folder>

en.txt is the reference: every text is there. Another language's file may leave texts out; those are
shown in English. Each line is  key = text  ; a line that starts with # is a note. A text keeps its
%d, %s, %lu ... in the same order as in en.txt; \\n starts a new line. Run by build.py --3ds."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FORMAT = re.compile(r'%[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[diouxXcsfgeEG%]')


def read(code):
    path = os.path.join(HERE, code + '.txt')
    texts, problems = {}, []
    with open(path, encoding='utf-8-sig') as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip('\r\n')
            if not line.strip() or line.lstrip().startswith('#'):
                continue
            key, eq, text = line.partition('=')
            key = key.strip()
            if not eq or not re.fullmatch(r'[a-z][a-z0-9_]*', key):
                problems.append('%s.txt line %d: expected  key = text' % (code, n))
            elif key in texts:
                problems.append('%s.txt line %d: %s is there twice' % (code, n, key))
            else:
                texts[key] = text.strip()
    return texts, problems


def languages():
    return sorted(n[:-4] for n in os.listdir(HERE) if n.endswith('.txt'))


def c_string(s):
    s = s.replace('"', '\\"')
    return '"' + re.sub(r'\\(?![n"\\])', r'\\\\', s) + '"'


def write_if_changed(path, text):
    if os.path.exists(path) and open(path, encoding='utf-8').read() == text:
        return
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    code, out = sys.argv[1], sys.argv[2]
    if code not in languages():
        sys.exit('bottom screen language %s: there is no 3ds/lang/%s.txt (there are: %s)'
                 % (code, code, ', '.join(languages())))
    base, problems = read('en')
    texts, more = read(code) if code != 'en' else (dict(base), [])
    problems += more
    for key, text in texts.items():
        if key not in base:
            problems.append('%s.txt: %s is not in en.txt' % (code, key))
        elif FORMAT.findall(text) != FORMAT.findall(base[key]):
            problems.append('%s.txt: %s needs %s, in that order' % (code, key, ' '.join(FORMAT.findall(base[key])) or 'no %'))
    if problems:
        sys.exit('\n'.join(problems))
    missing = [k for k in base if k not in texts]
    if missing:
        print('bottom screen in %s: %d texts are not translated, shown in English (%s)'
              % (code, len(missing), ', '.join(missing[:8]) + (' ...' if len(missing) > 8 else '')))
    lines = ['/* made by 3ds/lang/make_text.py from 3ds/lang/%s.txt: change that file, not this one */' % code,
             '#pragma once', '#define UI_LANG "%s"' % code]
    lines += ['#define TX_%s %s' % (k, c_string(texts.get(k, base[k]))) for k in base]
    os.makedirs(os.path.join(out, 'obj'), exist_ok=True)
    write_if_changed(os.path.join(out, 'obj', 'ui_text.h'), '\n'.join(lines) + '\n')
    desc = texts.get('app_description', base['app_description']).replace('$', '$$')
    write_if_changed(os.path.join(out, 'ui_lang.mk'), 'APP_DESCRIPTION := %s\n' % desc)


if __name__ == '__main__':
    main()
