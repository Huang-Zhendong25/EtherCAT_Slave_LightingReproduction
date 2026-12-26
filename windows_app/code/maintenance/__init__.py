"""ET1100 SII 维护界面。模型层可独立于 PySide6 使用。"""
__all__ = ["MaintenancePage"]


def __getattr__(name):
    if name == "MaintenancePage":
        from .page import MaintenancePage
        return MaintenancePage
    raise AttributeError(name)
