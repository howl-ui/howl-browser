import { h } from './dom.js';

// Snow for the start page: it falls, and it lies along the bottom. It rests while Howl is not the
// window in use, and moves at 30 frames a second, which is enough for snow and half the work.
const FRAME = 1000 / 30;
const AREA = 7500; // one flake for this many square pixels
const MOST = 260;
const GROUND = 130; // height of the picture the lying snow is drawn in

interface Flake { x: number; y: number; near: number; size: number; speed: number; sway: number; turn: number; phase: number; light: number }

const canvas = (name: string) => h('canvas', { class: name, hidden: true, aria: { hidden: 'true' } });

// Fits a canvas to its place on the page, in the pixels of the screen.
function fit(element: HTMLCanvasElement): [CanvasRenderingContext2D, number, number] {
  const [width, height] = [element.offsetWidth, element.offsetHeight];
  element.width = Math.round(width * devicePixelRatio);
  element.height = Math.round(height * devicePixelRatio);
  const context = element.getContext('2d')!;
  context.setTransform(devicePixelRatio, 0, 0, devicePixelRatio, 0, 0);
  return [context, width, height];
}

// A flake out of focus: bright in the middle, with no edge.
function softFlake(): HTMLCanvasElement {
  const element = h('canvas', { width: 32, height: 32 });
  const context = element.getContext('2d')!;
  const glow = context.createRadialGradient(16, 16, 0, 16, 16, 16);
  glow.addColorStop(0, 'rgb(255 255 255)');
  glow.addColorStop(0.35, 'rgb(250 251 255 / 0.85)');
  glow.addColorStop(1, 'rgb(240 244 255 / 0)');
  context.fillStyle = glow;
  context.fillRect(0, 0, 32, 32);
  return element;
}

// Snow that has been lying for a while: long, uneven drifts with light on the slopes that face
// left. The same shape every time, so that it does not jump from one new tab to the next.
function drift(element: HTMLCanvasElement, base: number, tall: number, seed: number, top: string, bottom: string): void {
  const [context, width, height] = fit(element);
  // Measured from the right, where the picture stands, so that the snow around it is always as deep.
  const hills = (x: number) => Math.sin((width - x) * 0.0047 + seed) * tall + Math.sin((width - x) * 0.0123 + seed * 2.3) * tall * 0.4;
  const surface = (x: number) => height - base - hills(x) - Math.sin(x * 0.041 + seed * 5) * 1.1 - Math.sin(x * 0.19 + seed) * 0.35;
  const path = new Path2D();
  path.moveTo(0, height);
  for (let x = 0; x <= width + 3; x += 3) path.lineTo(x, surface(x));
  path.lineTo(width + 3, height);
  const shade = context.createLinearGradient(0, height - base - tall, 0, height);
  shade.addColorStop(0, top);
  shade.addColorStop(1, bottom);
  context.shadowColor = top; // loose snow on the edge
  context.shadowBlur = 5 * devicePixelRatio;
  context.fillStyle = shade;
  context.fill(path);
  context.shadowBlur = 0;
  context.clip(path);
  for (let x = 0; x <= width; x += 2) {
    const slope = hills(x - 30) - hills(x + 30); // above 0 where it falls away to the right
    const side = context.createLinearGradient(0, surface(x), 0, surface(x) + base);
    side.addColorStop(0, slope > 0 ? `rgb(58 70 98 / ${Math.min(0.4, slope * 0.055)})` : `rgb(255 255 255 / ${Math.min(0.45, -slope * 0.06)})`);
    side.addColorStop(1, 'rgb(128 140 165 / 0)');
    context.fillStyle = side;
    context.fillRect(x, surface(x) - 4, 2, base + 8);
  }
  let state = 1 + Math.round(seed * 1000);
  const random = () => (state = (state * 16807) % 2147483647) / 2147483647;
  for (let i = 0; i < width * 0.9; i++) {
    const [x, deep] = [random() * width, random()];
    context.fillStyle = random() < 0.5 ? 'rgb(255 255 255 / 0.35)' : 'rgb(70 80 100 / 0.13)';
    context.fillRect(x, surface(x) + deep * deep * base, 1 + random() * 1.4, 1);
  }
}

export interface Snow {
  behind: HTMLElement; // what stands on the page goes between these two
  before: HTMLElement[];
  show(on: boolean, moving: boolean): void;
  stop(): void;
}

export function snowfall(): Snow {
  const [far, falling, near] = [canvas('drift'), canvas('snow'), canvas('drift')];
  const flake = softFlake();
  let context: CanvasRenderingContext2D | null = null;
  let flakes: Flake[] = [];
  let [width, height] = [0, 0];
  let time = 20 + Math.random() * 60; // seconds of falling, so that a rest leaves every flake where it was
  let last = 0;
  let frame = 0;
  let timer = 0;
  let running = false;

  function draw(): void {
    if (!context) return;
    context.clearRect(0, 0, width, height);
    const wind = time * 7 + Math.sin(time * 0.13) * 60 + Math.sin(time * 0.37) * 18;
    for (const f of flakes) {
      const across = width + 40;
      const x = f.x * across + wind * (0.4 + f.near) + Math.sin(time * f.turn + f.phase) * f.sway;
      const y = (f.y * (height + 24) + time * f.speed) % (height + 24);
      context.globalAlpha = f.light;
      context.drawImage(flake, (((x % across) + across) % across) - 20 - f.size, y - 12 - f.size, f.size * 2, f.size * 2);
    }
  }
  // A timer between the frames, because asking for every frame of the screen costs as much as drawing it.
  function step(now: number): void {
    time += Math.min(now - last, 100) / 1000;
    last = now;
    draw();
    timer = setTimeout(() => { frame = requestAnimationFrame(step); }, FRAME - 4);
  }
  const observer = new ResizeObserver(() => {
    if (falling.hidden || !falling.offsetWidth) return;
    [context, width, height] = fit(falling);
    const count = Math.min(MOST, Math.round((width * height) / AREA));
    while (flakes.length < count) {
      const near = Math.random() ** 3; // most are far away: small, faint and slow
      flakes.push({
        x: Math.random(), y: Math.random(), near, size: 1.4 + near * 5 + Math.random() * 0.8, speed: 20 + near * 48 + Math.random() * 10,
        sway: 3 + Math.random() * 9 + near * 8, turn: 0.4 + Math.random() * 0.8, phase: Math.random() * 7, light: 0.35 + Math.random() * 0.35 + near * 0.15,
      });
    }
    flakes = flakes.slice(0, count);
    draw();
    drift(far, 56, 17, 3.4, '#7f8797', '#4d5462');
    drift(near, 34, 11, 1, '#eceff5', '#a4adbd');
  });
  observer.observe(falling);

  function run(on: boolean): void {
    if (on === running) return;
    running = on;
    cancelAnimationFrame(frame);
    clearTimeout(timer);
    last = performance.now();
    if (on) frame = requestAnimationFrame(step);
  }
  for (const element of [far, near]) element.style.height = `${GROUND}px`;
  return {
    behind: far, before: [falling, near],
    show(on, moving) {
      for (const element of [far, falling, near]) element.hidden = !on;
      run(on && moving);
    },
    stop() {
      run(false);
      observer.disconnect();
    },
  };
}
