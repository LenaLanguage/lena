const fs = require('node:fs')
const path = require('node:path')
const assert = require('node:assert/strict')
const tm = require('vscode-textmate')
const onig = require('vscode-oniguruma')
const grammar = require('../syntaxes/lena.tmLanguage.json')
const theme = require('../themes/lena-night.json')

async function test() {
  await onig.loadWASM(fs.readFileSync(require.resolve('vscode-oniguruma/release/onig.wasm')))
  const registry = new tm.Registry({
    theme: { settings: theme.tokenColors },
    onigLib: Promise.resolve({
      createOnigScanner: patterns => new onig.OnigScanner(patterns),
      createOnigString: text => new onig.OnigString(text)
    }),
    loadGrammar: async scope => scope === grammar.scopeName ? grammar : null
  })
  const g = await registry.loadGrammar(grammar.scopeName)
  function check(line, fragment, scope) {
    const token = g.tokenizeLine(line, tm.INITIAL).tokens.find(
      t => line.slice(t.startIndex, t.endIndex) === fragment)
    assert(token?.scopes.includes(scope + '.lena'), JSON.stringify({line, fragment, scope, token}))
  }
  check('morphism kilometer -> meter(x) {', 'morphism', 'storage.type')
  check('morphism kilometer -> meter(x) {', '->', 'keyword.operator.morphism')
  check('match (value) {', 'match', 'keyword.control')
  check('i32(n) => println(n)', '=>', 'keyword.operator')
  check('let p:percentage?', '?', 'keyword.operator')
  check('positive = { x:i32 | x > 0 }', '|', 'keyword.operator')
  check('state = enum(u8) { idle }', 'enum', 'storage.type')
  check('let x:f32 = 1.25e-4', '1.25e-4', 'constant.numeric.float')
  check('let x:f32 = 1.25', 'f32', 'storage.type.primitive')
  check('let a = 1//2 + 1//3 # 3', '1//3', 'constant.numeric.rational')
  check('let a = 1//2 # text', '# text', 'comment.line.number-sign')
  check('if (x on -3...0) {', '...', 'keyword.operator.range')
  check('if (x in .0..3) {', 'in', 'keyword.operator.word')
  check('println("Привет # @{name}")', 'name', 'variable.other.interpolation')
  check("putchar('Л')", "'Л'", 'string.quoted.single')
  check('combine~T(a:T):T {', 'combine', 'entity.name.function')
  check('return @LLVM::add(a,b)', '@LLVM::add', 'support.function.intrinsic')
  check('let text:char[*]', 'char', 'storage.type.primitive')
  check('let rows:i32[][*]', 'i32', 'storage.type.primitive')
  check('operator on~T(x:T)', 'on', 'entity.name.function.operator')
  check('let r:range~u17', 'u17', 'storage.type.primitive')
  check('import console as cs', 'cs', 'entity.name.namespace')
  check('cs::println(x)', 'cs', 'entity.name.namespace')
  check('cs::println(x)', 'println', 'entity.name.function')
  check('axiom (x:self) {', 'axiom', 'storage.type')
  check('println("@{plus(a,b)}")', 'plus', 'entity.name.function')
  check('if (not true or false)', 'not', 'keyword.operator.word')
  check('let ok = true', 'true', 'constant.language.boolean')
  let count = 0
  for (const dir of ['examples', 'std']) {
    const root = path.resolve(__dirname, '../..', dir)
    for (const file of fs.readdirSync(root, {recursive:true}).filter(f => f.endsWith('.le'))) {
      let state = tm.INITIAL
      for (const line of fs.readFileSync(path.join(root,file),'utf8').split(/\r?\n/)) {
        const result = g.tokenizeLine(line, state, 500)
        assert(!result.stoppedEarly, file)
        state = result.ruleStack
        assert.equal(state.depth, 1, file + ': ' + line)
      }
      count++
    }
  }
  console.log('19 token checks passed. Tokenized ' + count + ' Lena files.')
  registry.dispose()
}
test().catch(error => { console.error(error); process.exitCode = 1 })
