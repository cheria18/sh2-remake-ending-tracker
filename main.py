"""SH2 Remake Ending Tracker - entry point."""
import ctypes
import os
import sys

APP_USER_MODEL_ID = "SH2Remake.EndingTracker.1"


def resource_path(rel: str) -> str:
    """Path to a bundled asset: works from source and inside a PyInstaller bundle."""
    base = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
    return os.path.join(base, rel)


def set_windows_app_id() -> None:
    """Ensure Windows taskbar uses our custom window/app icon rather than python.exe's."""
    if sys.platform == "win32":
        try:
            ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID(APP_USER_MODEL_ID)
        except Exception:  # noqa
            pass


# Keep bytecode caches inside the project folder.
if not getattr(sys, "frozen", False):
    sys.pycache_prefix = os.path.join(os.path.dirname(os.path.abspath(__file__)), ".pycache")

if __name__ == "__main__":
    set_windows_app_id()
    from ui import run
    run()
