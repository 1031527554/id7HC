// 一次性维护脚本：按 JSON 里的键值做精确替换（避免 PowerShell 的引号/编码陷阱）
const fs = require('fs');
const edits = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'));
let changed = 0;
for (const e of edits) {
    const text = fs.readFileSync(e.file, 'utf8');
    if (!text.includes(e.from)) {
        console.log('MISS ' + e.file + ' :: ' + e.from.slice(0, 60).replace(/\n/g, '\\n'));
        process.exitCode = 1;
        continue;
    }
    fs.writeFileSync(e.file, text.split(e.from).join(e.to));
    changed += 1;
    console.log('ok   ' + e.file);
}
console.log('applied ' + changed + '/' + edits.length);
