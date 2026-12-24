"""把 web/ 下的 index.html + style.css + mqtt.min.js + aliyun_sign.js +
remote_protocol.js + remote.js 合并成单个 HTML，便于手机离线打开或直接发到手机。

用法：python web/build_single.py
输出：web/drone_remote.html
"""

import os

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = HERE
OUT = os.path.join(HERE, 'drone_remote.html')

SCRIPTS = ('mqtt.min.js', 'aliyun_sign.js', 'remote_protocol.js', 'remote.js')


def read(name):
    # newline='' 保留原始行尾，避免与仓库内的 CRLF 混用
    with open(os.path.join(SRC, name), encoding='utf-8', newline='') as handle:
        return handle.read()


def inline_script(name):
    # 防止脚本内容中的 </script 提前结束标签
    js = read(name).replace('</script', '<\\/script')
    return '<script>\n' + js + '\n</script>'


html = read('index.html')

css_tag = '<link rel="stylesheet" href="style.css">'
assert html.count(css_tag) == 1, css_tag
html = html.replace(css_tag, '<style>\n' + read('style.css') + '\n</style>')

for name in SCRIPTS:
    tag = '<script src="%s"></script>' % name
    assert html.count(tag) == 1, tag
    html = html.replace(tag, inline_script(name))

with open(OUT, 'w', encoding='utf-8', newline='') as handle:
    handle.write(html)

print('written', OUT, os.path.getsize(OUT), 'bytes')
