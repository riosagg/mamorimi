"""Keep generated QR cards out of Git's public source tree."""

from pathlib import Path


def private_qr_output(path):
    """Return the resolved path if it is private to the worktree or outside Git."""
    target = Path(path).resolve()
    markers = (folder / ".git" for folder in (target, *target.parents))
    marker = next((git for git in markers if git.is_file() or (git / "HEAD").is_file()), None)
    root = marker.parent if marker is not None else None
    if root is not None and not target.is_relative_to(root / "secrets"):
        raise ValueError("出力先がリポジトリ内の secrets/ の外です。"
                         "リポジトリ内では secrets/ を、外では非公開のフォルダを指定してください。")
    return target
