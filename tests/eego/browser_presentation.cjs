const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const qml = fs.readFileSync(require('node:path').join(__dirname,'../../apps/Eego/Main.qml'),'utf8');
const source = qml.slice(qml.indexOf('function browserPresentation('),qml.indexOf('function revealBrowserTask('));
const present = vm.runInNewContext(`(${source.trim()})`,{qsTr:s=>s});
const failure = {id:4,status:'failed',error:{message:'403'},capabilities:{retry:true}};
const view = present([failure,{...failure,id:5}],{4:0},100);
assert.equal(view.tasks[0].confirmingBrowser,true);
assert.equal(view.tasks[0].error,null);
assert.equal(view.tasks[0].capabilities.retry,false);
assert.equal(view.tasks[1].status,'failed');
assert.equal(failure.error.message,'403');
assert.equal(present([failure],view.checks,5099).tasks[0].status,'fetching');
assert.equal(present([failure],view.checks,5100).tasks[0],failure);
for(const t of [{status:'downloading',recovery:{state:'browser'}},{status:'completed'},{status:'downloading',bytes:42}]){
  const result=present([{...t,id:4}],view.checks,500);
  assert.equal(result.tasks[0].status,t.status);
  assert.equal(present([failure],result.checks,600).tasks[0],failure);
}
console.log('Browser handoff UI transitions passed');
