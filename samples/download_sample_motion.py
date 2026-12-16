#!/usr/bin/env python3
"""サンプルモーション（Samba Dancing, Mixamoリグ）をダウンロードする。

three.js の公式サンプルFBXを取得し、カレントフォルダへ保存する。
取得したFBXは、エディタの Animator コンポーネントの Motion に指定して使える。
Mixamo (https://www.mixamo.com) からダウンロードしたモーションFBXも同様に使える。
"""

import urllib.request

URL = "https://raw.githubusercontent.com/mrdoob/three.js/dev/examples/models/fbx/Samba%20Dancing.fbx"
OUTPUT = "SambaDancing.fbx"


def main() -> None:
    print(f"Downloading {URL} ...")
    urllib.request.urlretrieve(URL, OUTPUT)
    print(f"Saved to {OUTPUT}")


if __name__ == "__main__":
    main()
