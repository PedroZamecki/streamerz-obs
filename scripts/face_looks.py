"""Check the looks of the face filters and put them, with the drawing code, into C++ headers."""
import json
import sys
from pathlib import Path

FACE = Path(__file__).resolve().parents[1]/'face'
GROUPS = ('animals', 'glasses', 'hats', 'makeup', 'paint', 'shape', 'magic', 'season', 'colour', 'room')


def text(value):
    """As string literals: MSVC takes 16 KiB in one and 64 KiB in all."""
    if len(value) > 60000:
        raise SystemExit('too long for one text')
    return '\n'.join('R"look('+value[i:i+8000]+')look"' for i in range(0, len(value), 8000))


def numbers(data):
    return ',\n'.join(','.join(map(str, data[at:at+64])) for at in range(0, len(data), 64))


def looks():
    out = []
    for path in sorted((FACE/'looks').glob('*.json')):
        look = json.loads(path.read_text(encoding='utf-8'))
        if look.get('id') != path.stem or look.get('group') not in GROUPS:
            raise SystemExit(f'{path.name}: the id is the name of the file, the group one of {", ".join(GROUPS)}')
        out.append(look)
    return sorted(out, key=lambda look: (GROUPS.index(look['group']), look['id']))


if __name__ == '__main__':
    folder = Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    with (folder/'looks.h').open('w', encoding='utf-8', newline='\n') as header:
        header.write('#pragma once\nnamespace face {\nstruct Drawn { const char *id, *text; };\nconstexpr Drawn looks[] = {\n')
        for look in looks():
            header.write(f'{{"{look["id"]}", {text(json.dumps(look, separators=(",", ":")))}}},\n')
        header.write('};\nconstexpr Drawn effects[] = {\n')
        for path in sorted((FACE/'effects').glob('*.json')):
            item = json.loads(path.read_text(encoding='utf-8'))
            if item['id'] != path.stem or not item['effect']:
                raise SystemExit(f'{path.name}: expected an effect with the same id')
            header.write(f' {{"{item["id"]}", {text(json.dumps(item, separators=(",", ":")))}}},\n')
        header.write('};\n}\n')
    with (folder/'art.h').open('w', encoding='utf-8', newline='\n') as header:
        header.write('#pragma once\nnamespace face {\n')
        names = [look[kind] for look in looks() for kind in ('image', 'model') if look.get(kind)]
        for i, name in enumerate(names):
            if Path(name).name != name:
                raise SystemExit(f'{name}: put the file beside the look')
            data = (FACE/'looks'/name).read_bytes()
            header.write(f'inline constexpr unsigned char art_{i}[] = {{\n'+numbers(data)+'};\n')
        dummy = (FACE/'dummy.bin').read_bytes()
        header.write('inline constexpr unsigned char dummy_model[] = {\n'+numbers(dummy)+'};\n')
        header.write('struct Packed { const char *name; const unsigned char *data; unsigned size; };\n')
        header.write('inline constexpr Packed packed[] = {\n')
        header.write(''.join(f'{{"{name}", art_{i}, sizeof art_{i}}},\n' for i, name in enumerate(names))+'};\n}\n')
    with (folder/'effect.h').open('w', encoding='utf-8', newline='\n') as header:
        drawing = (FACE/'draw.effect').read_text(encoding='utf-8')
        header.write('#pragma once\nnamespace face {\nconstexpr char drawing[] =\n'+text(drawing)+';\n}\n')
    with (folder/'compute-text.h').open('w', encoding='utf-8', newline='\n') as header:
        jobs = (FACE/'compute.glsl').read_text(encoding='utf-8')
        header.write('#pragma once\nnamespace face {\nconstexpr char compute_text[] =\n'+text(jobs)+';\n}\n')
    # Release builds only have the SDK. The sheet is made by face-test with a complete libobs.
    with (folder/'thumbnails.h').open('w', encoding='utf-8', newline='\n') as header:
        data = (FACE/'thumbnails.png').read_bytes()
        header.write('#pragma once\nnamespace face {\ninline constexpr unsigned char thumbnails[] = {\n')
        header.write(numbers(data)+'};\n}\n')
    # The installer distributes just the binary, including the two OBS locales.
    def messages(locale):
        lines = (FACE/'locale'/f'{locale}.ini').read_text(encoding='utf-8').splitlines()
        return {key: json.loads(value) for key, value in (line.split('=', 1) for line in lines)}

    en, pt = messages('en-US'), messages('pt-BR')
    if en.keys() != pt.keys():
        raise SystemExit('missing face filter translations')
    with (folder/'messages.h').open('w', encoding='utf-8', newline='\n') as header:
        header.write('#pragma once\nnamespace face {\nstruct Message { const char *key, *en, *pt; };\nconstexpr Message messages[] = {\n')
        for key in en:
            header.write('{' + ', '.join(json.dumps(s, ensure_ascii=False) for s in (key, en[key], pt[key])) + '},\n')
        header.write('};\n}\n')
