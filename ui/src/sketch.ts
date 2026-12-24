// A box drawn the way the logo is: by hand, in pencil, going over the line twice and running a
// little past where it began.

const STEP = 5;
const PAST_THE_START = 34;
const RADIUS = 16;
const MARGIN = 6; // room around the box for the line to wander into
const SVG = 'http://www.w3.org/2000/svg';

// The point this far clockwise around a rounded box, from the start of its top edge, moved
// outwards by `out`.
function alongEdge(width: number, height: number, distance: number, out: number): [number, number] {
  const corner = (Math.PI / 2) * RADIUS;
  const [w, h] = [width - 2 * RADIUS, height - 2 * RADIUS];
  // Where each side starts, which way it runs, and how long it is.
  const sides: [number, number, number, number, number][] = [
    [0, 0, 1, 0, w], [w, 0, 0, 1, h], [w, h, -1, 0, w], [0, h, 0, -1, h],
  ];
  let left = distance;
  for (const [index, [x, y, dx, dy, length]] of sides.entries()) {
    const [ox, oy] = [dy, -dx]; // outwards
    const reach = RADIUS + out;
    if (left <= length) return [RADIUS + x + dx * left + ox * reach, RADIUS + y + dy * left + oy * reach];
    left -= length;
    if (left <= corner || index === 3) {
      const turn = Math.min(left, corner) / RADIUS;
      const [tx, ty] = [ox * Math.cos(turn) + dx * Math.sin(turn), oy * Math.cos(turn) + dy * Math.sin(turn)];
      return [RADIUS + x + dx * length + tx * reach, RADIUS + y + dy * length + ty * reach];
    }
    left -= corner;
  }
  throw new Error('the last side always returns');
}

function line(width: number, height: number, start: number, seed: number, spread: number): string {
  const [w, h] = [width + 2 * spread, height + 2 * spread];
  const around = 2 * (w + h - 4 * RADIUS) + 2 * Math.PI * RADIUS;
  let path = '';
  for (let along = 0; along <= around + PAST_THE_START; along += STEP) {
    const wobble = Math.sin(along * 0.019 + seed) * 1.1 + Math.sin(along * 0.071 + seed * 3) * 0.45;
    const [x, y] = alongEdge(w, h, (start + along) % around, wobble);
    path += `${path ? 'L' : 'M'}${(x - spread + MARGIN).toFixed(2)} ${(y - spread + MARGIN).toFixed(2)}`;
  }
  return path;
}

// Draws the outline of `box` and keeps it fitting. Its colour comes from the style sheet.
export function sketchOutline(box: HTMLElement): void {
  const svg = document.createElementNS(SVG, 'svg');
  svg.setAttribute('class', 'sketch');
  svg.setAttribute('aria-hidden', 'true');
  const strokes = [[0, 0, 0, 0.85], [260, 2.6, 1.6, 0.4]].map(([start, seed, spread, strength]) => {
    const path = document.createElementNS(SVG, 'path');
    path.setAttribute('stroke-opacity', String(strength));
    svg.append(path);
    return (width: number, height: number) => path.setAttribute('d', line(width, height, start!, seed!, spread!));
  });
  box.prepend(svg);
  new ResizeObserver(() => {
    const { offsetWidth: width, offsetHeight: height } = box;
    if (width < 2 * RADIUS || height < 2 * RADIUS) return;
    svg.setAttribute('viewBox', `0 0 ${width + 2 * MARGIN} ${height + 2 * MARGIN}`);
    for (const draw of strokes) draw(width, height);
  }).observe(box);
}
