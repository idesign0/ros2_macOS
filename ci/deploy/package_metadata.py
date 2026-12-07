"""Validate colcon environment hooks before distributing an install tree."""
from pathlib import Path


def incomplete_packages(tree):
    """Find unregistered ament install fragments, but reject damaged packages."""
    tree = Path(tree)
    markers = tree / "share/colcon-core/packages"
    orphaned, broken = [], []
    for marker in sorted(markers.glob("*")):
        if not marker.is_file():
            continue
        package = tree / "share" / marker.name
        dsv = package / "package.dsv"
        if not dsv.is_file():
            continue
        missing = []
        for line in dsv.read_text().splitlines():
            parts = line.split(";")
            if len(parts) != 2 or parts[0] != "source":
                continue
            target = Path(parts[1])
            if (target.parent == Path("share") / marker.name
                    and target.name in ("local_setup.sh", "local_setup.bash", "local_setup.zsh")
                    and not (tree / target).is_file()):
                missing.append(parts[1])
        if not missing:
            continue
        registered = tree / "share/ament_index/resource_index/packages" / marker.name
        if registered.exists() or (package / "package.xml").exists():
            broken.append(f"{marker.name}: missing {', '.join(missing)}")
        else:
            orphaned.append(marker.name)
    # Do not publish dependants whose required package is incomplete.
    for marker in sorted(markers.glob("*")):
        if marker.is_file() and marker.name not in orphaned:
            absent = set(marker.read_text().strip().split(":")) & set(orphaned)
            if absent:
                broken.append(f"{marker.name}: depends on incomplete {', '.join(sorted(absent))}")
    if broken:
        raise RuntimeError("Incomplete package installation:\n" + "\n".join(broken))
    return orphaned


def quarantine_incomplete_packages(tree):
    """Remove only orphan markers from discovery; retain all files for diagnosis."""
    tree = Path(tree)
    packages = incomplete_packages(tree)
    for name in packages:
        marker = tree / "share/colcon-core/packages" / name
        saved = tree / ".incomplete-colcon-packages" / name
        saved.parent.mkdir(exist_ok=True)
        if saved.exists():
            raise RuntimeError(f"Refusing to overwrite diagnostic marker: {saved}")
        marker.rename(saved)
        print(f"::warning::excluded incomplete package from colcon discovery: {name}")
    return packages
