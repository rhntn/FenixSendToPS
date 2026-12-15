const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.resolve(__dirname, '..');
const headerPath = path.join(root, 'include', 'fenix_brand.h');
const webPath = path.join(root, 'web', 'index.html');
const marker = 'static const char HTML_PAGE[] =\n';
const header = fs.readFileSync(headerPath, 'utf8').replace(/\r\n/g, '\n');
const mark = header.indexOf(marker);
if (mark < 0) throw new Error('HTML_PAGE marker not found');
const start = mark + marker.length;

if (process.argv[2] === '--extract') {
    const literals = header.slice(start).trim().replace(/;$/, '').split('\n');
    fs.writeFileSync(webPath, literals.map(line => JSON.parse(line)).join(''));
} else {
    const page = fs.readFileSync(webPath, 'utf8').replace(/\r\n/g, '\n');
    const script = page.match(/<script>([\s\S]*?)<\/script>/);
    if (!script) throw new Error('The transfer page script is missing');
    new vm.Script(script[1]);
    const literals = page.match(/[\s\S]{1,120}/gu).map(line => JSON.stringify(line));
    fs.writeFileSync(headerPath, header.slice(0, start) + literals.join('\n') + ';\n');
}
