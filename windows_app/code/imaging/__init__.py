"""Lighting desk HDR integration, with lazy image/Qt imports for batch and CLI users."""


def create_pages(host):
    from .pages import create_pages as create
    return create(host)


def solve_xyy(x, y, Y, ma, **options):
    from .mixing import solve_xyy as solve
    return solve(x, y, Y, ma, **options)
