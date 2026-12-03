// Regenerate the Chinese fonts used by the music page (track title / artist).
// Usage: node scripts/generate_cn_fonts.mjs
// Requires npx lv_font_conv and the bundled SourceHanSansSC OTF.
// Run from anywhere; paths are resolved relative to the repo root.
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import path from 'node:path';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(__dirname, '..');

// GB2312 level-1 Hanzi (rows 0xB0..0xD7, cols 0xA1..0xFE) = 3755 common chars.
// Decoding the codepage avoids embedding a huge literal on the command line.
const bufs = [];
for (let hi = 0xB0; hi <= 0xD7; ++hi) {
  for (let lo = 0xA1; lo <= 0xFE; ++lo) {
    try {
      bufs.push(new TextDecoder('gb2312').decode(Uint8Array.of(hi, lo)));
    } catch {
      // Invalid codepoint; skip.
    }
  }
}
// Common CJK punctuation + full-width digits used in track titles.
// Degree (U+00B0) and Celsius (U+2103) are included so the weather detail
// line ("体感 24°") does not render as a tofu box on the round display.
const symbols = bufs.join('') + '　，。！？、；：“”‘’（）《》—…·０１２３４５６７８９°℃';
const font = path.join(repo, 'third_party/lvgl/scripts/built_in_font/SourceHanSansSC-Normal.otf');

for (const size of [16, 20]) {
  const out = path.join(repo, `shared/nav_ui/assets/moto_font_cn_${size}.c`);
  execFileSync(
    'npx',
    [
      '--yes', 'lv_font_conv',
      '--font', font,
      '-r', '0x20-0x7F',
      '--symbols', symbols,
      '--size', String(size),
      '--bpp', '4',
      '--format', 'lvgl',
      '--no-kerning',
      '--lv-font-name', `moto_font_cn_${size}`,
      '-o', out,
    ],
    { cwd: repo, stdio: 'inherit', shell: process.platform === 'win32' },
  );
  console.log(`wrote ${out}`);
}
