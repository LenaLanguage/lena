const assert = require('node:assert/strict')
const fs = require('node:fs')
const tm = require('vscode-textmate')
const onig = require('vscode-oniguruma')
const grammar = require('../syntaxes/lena.tmLanguage.json')
const { themes } = require('../package.json').contributes
const code = [
  'import console as cs',
  'import rational as *',
  'import range as *',
  '',
  '# Точная арифметика',
  'main():nil {',
  '    let a = 1//2 + 1//3',
  '    let x:u17 = 42',
  '    if (x on 0..100) {',
  '        cs::println("Лена · @{x}")',
  '        cs::println(a)',
  '    }',
  '}'
]

function luminance(hex) {
  const values = hex.slice(1).match(/../g).map(s => parseInt(s,16)/255)
    .map(x => x <= .04045 ? x/12.92 : ((x+.055)/1.055)**2.4)
  return .2126*values[0] + .7152*values[1] + .0722*values[2]
}
function contrast(a,b) {
  const [x,y] = [luminance(a),luminance(b)].sort((a,b) => a-b)
  return (y+.05)/(x+.05)
}

async function test() {
  await onig.loadWASM(fs.readFileSync(require.resolve('vscode-oniguruma/release/onig.wasm')))
  const previews = []
  for (const entry of themes) {
    const theme = require('../' + entry.path)
    const c = theme.colors
    assert.equal(entry.label, theme.name)
    assert.equal(entry.uiTheme, theme.type === 'light' ? 'vs' : 'vs-dark')
    for (const color of Object.values(c)) assert.match(color,/^#[a-f0-9]{6}([a-f0-9]{2})?$/i)
    const fg = c['editor.foreground'], bg = c['editor.background']
    const registry = new tm.Registry({
      theme: { settings: [{settings:{foreground:fg,background:bg}}, ...theme.tokenColors] },
      onigLib: Promise.resolve({
        createOnigScanner: p => new onig.OnigScanner(p),
        createOnigString: t => new onig.OnigString(t)
      }),
      loadGrammar: async scope => scope === grammar.scopeName ? grammar : null
    })
    const g = await registry.loadGrammar(grammar.scopeName)
    const map = registry.getColorMap()
    let state = tm.INITIAL
    const lines = code.map(line => {
      const result = g.tokenizeLine2(line,state)
      state = result.ruleStack
      const runs = []
      const t = result.tokens
      for(let j=0;j<t.length;j+=2) {
        const color = map[(t[j+1] >>> 15) & 511]
        runs.push({text:line.slice(t[j], t[j+2]), start:t[j], color, style:(t[j+1]>>>11)&15})
      }
      assert.equal(runs.map(r=>r.text).join(''),line)
      return runs
    })
    const min = Math.min(...theme.tokenColors.map(t=>contrast(t.settings.foreground,bg)))
    console.log(theme.name, min.toFixed(2), 'minimum syntax contrast')
    assert(min>=4.5,theme.name)
    for(const key of ['button','activityBarBadge','statusBar','editor','sideBar'])
      assert(contrast(c[key+'.foreground'],c[key+'.background'])>=4.5,theme.name+' '+key)
    const swatches = ['Control','Types','Calls','Text','Values'].map(
      key => theme.tokenColors.find(t=>t.name===key).settings.foreground)
    previews.push({name:theme.name,colors:c,lines,swatches})
    registry.dispose()
  }
  if(process.argv[2]) fs.writeFileSync(process.argv[2],JSON.stringify(previews))
}
test().catch(error=>{console.error(error);process.exitCode=1})
