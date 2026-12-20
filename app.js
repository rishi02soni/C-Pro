const $ = (s) => document.querySelector(s);
const loginView=$("#loginView"), appView=$("#appView"), modal=$("#studentModal");
const enc = (obj) => new URLSearchParams(obj).toString();
async function api(url, options={}) {
  const res=await fetch(url,{credentials:"same-origin",...options});
  const data=await res.json().catch(()=>({error:"Unexpected server response"}));
  if(!res.ok) throw new Error(data.error||"Request failed");
  return data;
}
function toast(msg){const t=$("#toast");t.textContent=msg;t.classList.add("show");setTimeout(()=>t.classList.remove("show"),2600)}
function showApp(){loginView.classList.add("hidden");appView.classList.remove("hidden");loadStats();loadStudents()}
async function checkSession(){try{await api("/api/me");showApp()}catch{loginView.classList.remove("hidden");appView.classList.add("hidden")}}
$("#loginForm").addEventListener("submit",async e=>{e.preventDefault();$("#loginError").textContent="";try{await api("/api/login",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:enc(Object.fromEntries(new FormData(e.target)))});showApp()}catch(err){$("#loginError").textContent=err.message}});
$("#logoutBtn").addEventListener("click",async()=>{await api("/api/logout",{method:"POST"});appView.classList.add("hidden");loginView.classList.remove("hidden")});
async function loadStats(){try{const s=await api("/api/stats");$("#statTotal").textContent=s.total;$("#statActive").textContent=s.active||0;$("#statCourses").textContent=s.courses;$("#statPresent").textContent=s.presentToday}catch(e){toast(e.message)}}
let students=[];
async function loadStudents(q=""){try{students=await api(`/api/students?q=${encodeURIComponent(q)}`);renderStudents();populateAttendance()}catch(e){toast(e.message)}}
function renderStudents(){const rows=$("#studentRows");rows.innerHTML="";$("#studentCount").textContent=`${students.length} record${students.length===1?"":"s"}`;$("#emptyState").classList.toggle("hidden",students.length!==0);students.forEach(s=>{const tr=document.createElement("tr");const initials=s.name.split(" ").map(x=>x[0]).slice(0,2).join("").toUpperCase();tr.innerHTML=`<td><div class="student-cell"><div class="student-avatar">${safe(initials)}</div>${safe(s.name)}</div></td><td>${safe(s.rollNo)}</td><td>${safe(s.course)}</td><td>${safe(s.semester||"—")}</td><td><span class="status ${s.status==="Active"?"":"inactive"}">${safe(s.status)}</span></td><td><div class="actions"><button class="mini-btn" data-edit="${s.id}">Edit</button><button class="mini-btn delete" data-delete="${s.id}">Delete</button></div></td>`;rows.appendChild(tr)});}
function safe(s){return String(s??"").replace(/[&<>"']/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;","'":"&#39;"}[c]))}
$("#searchInput").addEventListener("input",e=>loadStudents(e.target.value));
function openModal(student=null){$("#studentForm").reset();$("#formError").textContent="";$("#modalTitle").textContent=student?"Edit student":"Add student";$("#studentForm").elements.id.value=student?.id||"";["name","rollNo","email","phone","course","semester","gender","dob","status"].forEach(k=>{if(student)$("#studentForm").elements[k].value=student[k]||""});document.querySelectorAll(".edit-status").forEach(x=>x.classList.toggle("hidden",!student));modal.classList.remove("hidden")}
function closeModal(){modal.classList.add("hidden")}
$("#addBtn").onclick=()=>openModal();$("#quickAdd").onclick=()=>{switchPage("students");openModal()};document.querySelectorAll("[data-close]").forEach(x=>x.addEventListener("click",closeModal));
$("#studentRows").addEventListener("click",async e=>{const edit=e.target.dataset.edit,del=e.target.dataset.delete;if(edit){const s=students.find(x=>x.id==edit);openModal(s)}if(del&&confirm("Delete this student record? This also removes their attendance records.")){try{await api(`/api/students/${del}`,{method:"DELETE"});toast("Student deleted");loadStudents($("#searchInput").value);loadStats()}catch(err){toast(err.message)}}});
$("#studentForm").addEventListener("submit",async e=>{e.preventDefault();const data=Object.fromEntries(new FormData(e.target));const id=data.id;delete data.id;try{await api(id?`/api/students/${id}`:"/api/students",{method:id?"PUT":"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:enc(data)});closeModal();toast(id?"Student updated":"Student added");loadStudents($("#searchInput").value);loadStats()}catch(err){$("#formError").textContent=err.message}});
function switchPage(name){document.querySelectorAll(".page").forEach(p=>p.classList.add("hidden"));$(`#${name}Page`).classList.remove("hidden");document.querySelectorAll(".nav-item").forEach(b=>b.classList.toggle("active",b.dataset.page===name));$("#pageName").textContent=name[0].toUpperCase()+name.slice(1);if(name==="students")loadStudents($("#searchInput").value)}
document.querySelectorAll(".nav-item").forEach(b=>b.addEventListener("click",()=>switchPage(b.dataset.page)));document.querySelectorAll("[data-goto]").forEach(b=>b.addEventListener("click",()=>switchPage(b.dataset.goto)));
function populateAttendance(){const sel=$("#attendanceStudent");const old=sel.value;sel.innerHTML=students.map(s=>`<option value="${s.id}">${safe(s.name)} · ${safe(s.rollNo)}</option>`).join("");if(old)sel.value=old}
$("#attendanceDate").value=new Date().toISOString().slice(0,10);
$("#attendanceForm").addEventListener("submit",async e=>{e.preventDefault();try{await api("/api/attendance",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body:enc(Object.fromEntries(new FormData(e.target)))});$("#attendanceMessage").textContent="Attendance saved successfully.";loadStats()}catch(err){$("#attendanceMessage").textContent=err.message}});
checkSession();
