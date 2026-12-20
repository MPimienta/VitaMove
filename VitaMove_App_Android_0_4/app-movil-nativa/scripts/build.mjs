import {presentation,batteryPresentation} from './presentation.mjs';
import fs from 'node:fs/promises';
import {build} from 'esbuild';
await fs.rm('www',{recursive:true,force:true});
await fs.cp('web-stable','www',{recursive:true});
await build({entryPoints:['src/native-ui.js'],outfile:'www/native-ui.js',bundle:true,format:'iife',target:'es2020'});
let html=await fs.readFile('www/index.html','utf8');
html=presentation(html);
html=html.replace('</body>','<script defer src="native-ui.js"></script></body>');
await fs.writeFile('www/index.html',html);
console.log('Web estable conservada; puente nativo añadido a www');

await fs.writeFile('www/battery-ui.js',batteryPresentation(await fs.readFile('web-stable/battery-ui.js','utf8')));
