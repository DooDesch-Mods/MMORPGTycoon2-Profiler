"""Draw the cost bars bar_00.png to bar_20.png in assets/bars. Needs Pillow."""
from pathlib import Path
from PIL import Image, ImageDraw

ASSETS = Path(__file__).resolve().parents[1] / 'assets/bars'
WIDTH, HEIGHT, STEPS = 480, 56, 20
# Colors follow the ratings in include/meter.h: noticeable from 0.5 ms (step 5), heavy from 2 ms (step 10).
COLORS = ((10, (255, 98, 88)), (5, (255, 190, 72)), (0, (86, 214, 140)))

for step in range(STEPS + 1):
    image = Image.new('RGBA', (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle((0, 0, WIDTH - 1, HEIGHT - 1), HEIGHT // 2, fill=(8, 24, 44, 200))
    if step:
        color = next(color for start, color in COLORS if step >= start)
        draw.rounded_rectangle((0, 0, max(HEIGHT, WIDTH * step // STEPS) - 1, HEIGHT - 1), HEIGHT // 2, fill=(*color, 255))
    image.save(ASSETS / f'bar_{step:02d}.png', optimize=True)
print(f'info: wrote {STEPS + 1} bars to {ASSETS}')
