"""Shared pytest configuration for headless Genesis tests."""
from pathlib import Path
import sys

# Allow headless tests to import sibling helper modules (world_reference, physics_reference, etc.).
_TESTS_DIR = str(Path(__file__).resolve().parent)
if _TESTS_DIR not in sys.path:
    sys.path.insert(0, _TESTS_DIR)
