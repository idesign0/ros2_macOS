#!/usr/bin/env python3
"""Backport complete PCL linkage to the legacy multisensor_calibration target."""
from pathlib import Path
import sys


def patch(path):
    path = Path(path)
    text = path.read_text()
    if "${PCL_LIBRARIES}" in text:
        return False  # Newer upstream already links PCL explicitly.
    anchor = "target_link_libraries(${LIBRARY_TARGET_NAME}\n"
    if text.count(anchor) != 1:
        raise RuntimeError(f"Unexpected multisensor library link declaration: {path}")
    text = text.replace(anchor, """# PCL_NO_PRECOMPILE instantiates FLANN/Qhull code in this library itself.
# pcl_ros' legacy ament exports do not propagate all their link dependencies.
find_package(PCL REQUIRED COMPONENTS common features filters io kdtree registration
             sample_consensus search segmentation surface visualization)
""" + anchor + "    ${PCL_LIBRARIES}\n")
    # The complete PCL list includes visualization with its resolved location.
    text = text.replace("    pcl_visualization\n", "")
    path.write_text(text)
    return True


if __name__ == "__main__":
    if patch(sys.argv[1]):
        print("multisensor_calibration: link PCL and its FLANN/LZ4/Qhull dependencies")
