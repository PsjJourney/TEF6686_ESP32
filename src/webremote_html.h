#ifndef WEBREMOTE_HTML_H
#define WEBREMOTE_HTML_H

// Stored in flash (PROGMEM) so the page costs no RAM.
static const char REMOTE_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>TEF6686 遥控</title>
<style>
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;background:#0d1117;color:#e6edf3;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
.head{position:fixed;top:0;left:0;right:0;z-index:5;background:#161b22;border-bottom:1px solid #30363d;padding:8px 10px 6px}
.hin{max-width:480px;margin:0 auto}
.freq{font-size:38px;font-weight:700;line-height:1.05;text-align:center;color:#58a6ff;font-variant-numeric:tabular-nums}
.unit{font-size:14px;color:#8b949e;margin-left:4px;font-weight:500}
.meta{display:flex;justify-content:center;gap:5px;flex-wrap:wrap;margin:5px 0 4px}
.tag{font-size:10px;padding:2px 7px;border-radius:14px;background:#21262d;color:#8b949e;border:1px solid #30363d}
.tag.on{background:#1f6feb33;color:#79c0ff;border-color:#1f6feb88}
.tag.green{background:#23863655;color:#7ee787;border-color:#2ea043}
.bar{height:5px;background:#21262d;border-radius:4px;overflow:hidden;margin:4px 0}
.bar>i{display:block;height:100%;width:0;background:linear-gradient(90deg,#2ea043,#58a6ff);transition:width .3s}
.rds{min-height:17px;text-align:center;font-size:12px;color:#7ee787;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
main{padding:164px 10px 76px;max-width:480px;margin:0 auto}
.page{display:none}
.page.active{display:block}
.card{background:#161b22;border:1px solid #30363d;border-radius:12px;padding:11px;margin-bottom:9px}
h1{font-size:12px;margin:0 0 8px;color:#8b949e;font-weight:600;letter-spacing:.6px;text-transform:uppercase}
.row{display:flex;gap:6px;margin-bottom:6px}
.row>*{flex:1;min-width:0}
button,input,select{font:inherit;font-size:13px;border-radius:9px;border:1px solid #30363d;background:#21262d;color:#e6edf3;padding:9px 6px;min-height:40px;cursor:pointer}
button:active{background:#30363d;transform:scale(.98)}
button.big{font-size:20px;font-weight:700;background:#1f6feb33;border-color:#1f6feb88;color:#79c0ff}
button.on{background:#23863655;border-color:#2ea043;color:#7ee787}
button.sm{font-size:12px;padding:6px 4px;min-height:34px}
select,input[type=number]{width:100%;text-align:center;background:#0d1117;color:#e6edf3}
label{font-size:11px;color:#8b949e;display:block;margin:6px 0 4px}
input[type=range]{width:100%;accent-color:#58a6ff;min-height:24px;padding:0}
.sub{font-size:11px;color:#6e7681;text-align:center;margin:3px 0 6px}
.nav{position:fixed;bottom:0;left:0;right:0;z-index:5;display:flex;background:#161b22;border-top:1px solid #30363d;padding:6px 6px calc(6px + env(safe-area-inset-bottom))}
.nav>*{flex:1;min-width:0;font-size:12px;padding:8px 2px;min-height:44px;border-radius:8px;text-align:center;background:transparent;border:none;color:#8b949e}
.nav>.active{background:#1f6feb33;color:#79c0ff}
#presets{display:flex;flex-direction:column;gap:6px}
.pitem{display:flex;align-items:center;gap:5px;background:#0d1117;border:1px solid #30363d;border-radius:9px;padding:5px 7px}
.pitem .pn{width:22px;font-size:12px;color:#8b949e;text-align:center}
.pitem .pf{flex:1;min-width:0;text-align:left;font-size:13px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.pitem .pf small{display:block;color:#6e7681;font-size:10px;margin-top:2px}
.pitem button{flex:0 0 auto;min-height:30px;padding:4px 8px;font-size:11px}
#stnSearch{text-align:left}
.pitem{cursor:pointer}
.kv{display:flex;justify-content:space-between;font-size:12px;padding:3px 0;border-bottom:1px solid #21262d}
.kv:last-child{border:none}
.kv b{color:#79c0ff;font-weight:600}
#scanCanvas{display:block;width:100%;height:180px;background:#0d1117;border:1px solid #30363d;border-radius:8px;touch-action:none;cursor:pointer}
@media (orientation:landscape) and (min-width:640px){
  .head{padding:4px 10px 3px}
  .hin{max-width:none}
  .freq{font-size:24px}
  .meta{margin:2px 0}
  .bar{margin:2px 0;height:4px}
  .rds{min-height:14px;font-size:11px}
  main{padding:100px 10px 52px;max-width:none}
  .nav{padding:3px 4px calc(3px + env(safe-area-inset-bottom))}
  .nav>*{min-height:34px;padding:5px 2px;font-size:11px}
  #scan.active{display:grid;grid-template-columns:minmax(250px,320px) 1fr;gap:9px;align-items:start}
  #scan>.card{margin-bottom:0;padding:8px}
  #scan h1{margin-bottom:5px}
  #scan .sub{margin:2px 0 0}
  #scanCanvas{height:min(calc(100vh - 205px),460px);min-height:150px}
}
</style></head><body>
<div class="head"><div class="hin">
  <div class="freq"><span id="fval">----</span><span class="unit" id="funit">MHz</span></div>
  <div class="meta">
    <span class="tag" id="tband">FM</span>
    <span class="tag on" id="tdemod">WFM</span>
    <span class="tag" id="tstereo">立体声</span>
    <span class="tag" id="tsig">-- dBµV</span>
    <span class="tag" id="tbw">自动</span>
    <span class="tag" id="trds">RDS</span>
  </div>
  <div class="bar"><i id="sbar"></i></div>
  <div class="rds" id="tps"></div>
  <div class="rds" id="tstation" style="color:#79c0ff"></div>
</div></div>

<main>
<!-- ============ 1. 调谐 ============ -->
<section class="page" id="tune">
  <div class="card">
    <h1>调谐与频段</h1>
    <div class="row">
      <button class="big" onclick="tune(-1)">−</button>
      <button id="stepBtn" onclick="cycleStep()">步进 100 kHz</button>
      <button class="big" onclick="tune(1)">+</button>
    </div>
    <div class="row">
      <button onclick="cmd('C1')">◀ 搜索</button>
      <button onclick="cmd('C2')">搜索 ▶</button>
    </div>
    <label>直接输入频率</label>
    <div class="row">
      <input id="freqInput" type="number" inputmode="decimal" step="any" placeholder="101.1">
      <button onclick="setFreq()" style="flex:0 0 84px">调谐</button>
    </div>
    <label>频段</label>
    <div class="row" id="bandRow">
      <button class="sm" onclick="setBand('FM')" id="bFM">FM</button>
      <button class="sm" onclick="setBand('OIRT')" id="bOIRT">OIRT</button>
      <button class="sm" onclick="setBand('LW')" id="bLW">LW</button>
      <button class="sm" onclick="setBand('MW')" id="bMW">MW</button>
      <button class="sm" onclick="setBand('SW')" id="bSW">SW</button>
      <button class="sm" onclick="setBand('AIR')" id="bAIR">AIR</button>
    </div>
  </div>
  <div class="card">
    <h1>FM 带宽 / 滤波</h1>
    <select id="bwSel" onchange="cmd('W'+this.value)"></select>
    <div class="sub" id="tqual"></div>
    <div class="sub" id="trt"></div>
    <div class="sub" id="tnowStn"></div>
  </div>
</section>

<!-- ============ 快速扫频（XDR-GTK 风格） ============ -->
<section class="page" id="scan">
  <div class="card">
    <h1>快速扫频 · 实时频谱</h1>
    <div class="row">
      <button class="sm" onclick="scanPreset(87500,108000,100,0)">FM 全段</button>
      <button class="sm" onclick="scanPreset(87500,108000,50,0)">FM 精细</button>
      <button class="sm" onclick="scanPreset(530,1710,5,1)">MW</button>
    </div>
    <div class="row" style="margin-top:6px">
      <button class="sm" onclick="scanPreset(5900,18000,20,1)">SW 5.9–18</button>
      <button class="sm" onclick="scanPreset(3000,30000,50,1)">SW 3–30</button>
    </div>
    <label>起始 / 结束 / 步进（单位 kHz；FM 87.5 MHz = 87500）</label>
    <div class="row">
      <input id="scanStart" type="number" inputmode="numeric" value="87500">
      <input id="scanEnd" type="number" inputmode="numeric" value="108000">
      <input id="scanStep" type="number" inputmode="numeric" value="100">
    </div>
    <div class="row" style="margin-top:6px">
      <button id="btnScanGo" onclick="scanToggle()">开始扫频</button>
    </div>
    <div class="sub" id="scanProg">点击柱子可直接调谐到该频点</div>
  </div>
  <div class="card">
    <h1>频谱图</h1>
    <canvas id="scanCanvas" width="440" height="180" onclick="scanPick(event)" ontouchstart="scanPick(event)"></canvas>
    <div class="sub" id="scanAxis">87.5 — 108.0 MHz · dBµV</div>
  </div>
</section>

<!-- ============ 江苏 FM 台名表 ============ -->
<section class="page" id="stn">
  <div class="card">
    <h1>江苏 FM 台名表（省广电局 282 条）</h1>
    <div class="row"><select id="stnCity" onchange="renderStations()"></select></div>
    <div class="row"><input id="stnSearch" type="search" placeholder="搜频率 / 节目名 / 区县" oninput="renderStations()"></div>
    <div class="sub" id="stnNow"></div>
    <div class="sub" id="stnCount">加载中…</div>
  </div>
  <div class="card">
    <h1>点击直接调谐</h1>
    <div id="stnList"></div>
  </div>
</section>

<!-- ============ 2. SSB / 数字模式 ============ -->
<section class="page" id="ssb">
  <div class="card">
    <h1>解调模式</h1>
    <div class="row" id="demodRow"></div>
    <div class="sub" id="demodHint"></div>
  </div>
  <div class="card" id="ssbTuneCard">
    <h1>SSB 精细调谐</h1>
    <div class="sub" id="fineFreq">—</div>
    <div class="row">
      <button class="big" onclick="ssbTune(-1)">−</button>
      <button id="ssbStepBtn" onclick="cycleSsbStep()">步进 100 Hz</button>
      <button class="big" onclick="ssbTune(1)">+</button>
    </div>
    <div class="row" style="margin-top:6px">
      <button class="sm" onclick="fineNudge(-10)">−100 Hz</button>
      <button class="sm" onclick="fineNudge(-1)">−10 Hz</button>
      <button class="sm" onclick="fineNudge(1)">+10 Hz</button>
      <button class="sm" onclick="fineNudge(10)">+100 Hz</button>
    </div>
    <label>直接输入频率（kHz，可带小数，例如 14200.25）</label>
    <div class="row">
      <input id="ssbFreqInput" type="number" inputmode="decimal" step="0.01" placeholder="14200.25">
      <button onclick="setSsbFreq()" style="flex:0 0 84px">调谐</button>
    </div>
    <div class="row" style="margin-top:6px">
      <button class="sm" onclick="set('fine_step',st.finestep?'0':'1')" id="btnFineStep">10 Hz 微调</button>
      <button class="sm" onclick="cmd('~ZERO')" id="btnZero">零拍搜索</button>
    </div>
    <div class="sub">零拍搜索自动把 CW / PSK31 信号调到正确音调（需 tuner 滤波补丁）</div>
  </div>
  <div class="card">
    <h1>滤波器与模式设置</h1>
    <label id="bwAmLabel">滤波器带宽</label>
    <div class="row" id="bwAmRow"></div>
    <div class="row" style="margin-top:6px">
      <button class="sm" onclick="set('agc_fast',st.agc_fast?'0':'1')" id="btnAgcFast">AGC 快</button>
      <button class="sm" onclick="set('nr',st.nr?'0':'1')" id="btnNr">NR</button>
    </div>
    <div id="samOpts" style="display:none">
      <label>SAM 边带</label>
      <div class="row">
        <button class="sm" onclick="set('sam_side',0)" id="sam0">双边带</button>
        <button class="sm" onclick="set('sam_side',1)" id="sam1">上边带</button>
        <button class="sm" onclick="set('sam_side',2)" id="sam2">下边带</button>
      </div>
    </div>
    <div id="cwOpts" style="display:none">
      <label>CW 音调（零拍频率）</label>
      <select id="cwPitch" onchange="set('cw_pitch',this.value)">
        <option value="400">400 Hz</option><option value="500">500 Hz</option>
        <option value="600">600 Hz</option><option value="700">700 Hz</option>
        <option value="800">800 Hz</option><option value="900">900 Hz</option>
        <option value="1000">1000 Hz</option>
      </select>
      <div class="row" style="margin-top:6px">
        <button class="sm" onclick="set('cw_reverse',st.cw_reverse?'0':'1')" id="btnCwRev">CW 反边带</button>
      </div>
    </div>
    <div id="rttyOpts" style="display:none">
      <label>RTTY 速率 / 频移</label>
      <div class="row">
        <button class="sm" onclick="set('rtty_mode',0)" id="rm0">45.45/170</button>
        <button class="sm" onclick="set('rtty_mode',1)" id="rm1">50/450</button>
        <button class="sm" onclick="set('rtty_mode',2)" id="rm2">75/170</button>
      </div>
      <div class="row"><button class="sm" onclick="set('rtty_reverse',st.rtty_reverse?'0':'1')" id="btnRttyRev">RTTY 反码</button></div>
    </div>
  </div>
  <div class="card" id="decodeCard" style="display:none">
    <h1>CW / RTTY / PSK31 解码</h1>
    <div class="sub" id="decodeDetails"></div>
    <div id="decodedText" style="white-space:pre-wrap;font-size:13px;line-height:1.5;background:#0d1117;border:1px solid #30363d;border-radius:8px;padding:8px;min-height:54px;color:#7ee787"></div>
  </div>
</section>

<!-- ============ 3. 音频 ============ -->
<section class="page" id="audio">
  <div class="card">
    <h1>音量</h1>
    <div class="row">
      <button onclick="vol(-1)">音量 −</button>
      <button id="btnMute" onclick="mute()">静音</button>
      <button onclick="vol(1)">音量 +</button>
    </div>
    <div class="sub" id="tvol">0 dB</div>
  </div>
  <div class="card">
    <h1>接收与解调</h1>
    <label>立体声模式</label>
    <div class="row">
      <button class="sm" onclick="cmd('B0')" id="mStereo">立体声</button>
      <button class="sm" onclick="cmd('B1')" id="mMono">单声道</button>
      <button class="sm" onclick="cmd('B2')" id="mMPX">MPX</button>
    </div>
    <label>去加重</label>
    <div class="row">
      <button class="sm" onclick="cmd('D2')" id="dAuto">自动</button>
      <button class="sm" onclick="cmd('D0')" id="d50">50 µs</button>
      <button class="sm" onclick="cmd('D1')" id="d75">75 µs</button>
    </div>
    <label>iMS（多径抑制）/ EQ（通道均衡）</label>
    <div class="row">
      <button class="sm" onclick="cmd('G00')" id="g00">全开</button>
      <button class="sm" onclick="cmd('G10')" id="g10">仅 iMS</button>
      <button class="sm" onclick="cmd('G01')" id="g01">仅 EQ</button>
      <button class="sm" onclick="cmd('G11')" id="g11">全关</button>
    </div>
    <label>AGC 档位</label>
    <div class="row">
      <button class="sm" onclick="cmd('A0')" id="a0">0</button>
      <button class="sm" onclick="cmd('A1')" id="a1">1</button>
      <button class="sm" onclick="cmd('A2')" id="a2">2</button>
      <button class="sm" onclick="cmd('A3')" id="a3">3</button>
    </div>
    <label>天线</label>
    <div class="row">
      <button class="sm" onclick="cmd('Z0')" id="z0">A</button>
      <button class="sm" onclick="cmd('Z1')" id="z1">B</button>
      <button class="sm" onclick="cmd('Z2')" id="z2">C</button>
      <button class="sm" onclick="cmd('Z3')" id="z3">D</button>
    </div>
  </div>
  <div class="card">
    <h1>静噪与噪声抑制（菜单项）</h1>
    <div class="row">
      <button class="sm" onclick="tg('softmutefm')" id="kSoftFM">FM Softmute</button>
      <button class="sm" onclick="tg('softmuteam')" id="kSoftAM">AM Softmute</button>
    </div>
    <label>FM 噪声抑制</label>
    <select id="fmnb" onchange="set('fmnb',this.value)"></select>
    <label>AM 噪声抑制</label>
    <select id="amnb" onchange="set('amnb',this.value)"></select>
    <label>立体声触发阈值：<span id="stlVal">0</span></label>
    <select id="stl" onchange="set('stereolevel',this.value)"></select>
    <label>高切电平：<span id="hclVal">15</span> ×100 Hz</label>
    <input id="hcl" type="range" min="15" max="70" value="15" onchange="set('highcutlevel',this.value)">
    <label>高切门限偏移</label>
    <select id="hco" onchange="set('highcutoffset',this.value)"></select>
    <label>按键提示音</label>
    <select id="feedback" onchange="set('audiofeedback',this.value)">
      <option value="0">关</option><option value="1">开</option><option value="2">开 + 摩尔斯</option>
    </select>
  </div>
</section>

<!-- ============ 3. 存储频道 ============ -->
<section class="page" id="mem">
  <div class="card">
    <h1>存储频道 <button class="sm" style="float:right;flex:0 0 auto;padding:3px 9px;min-height:26px" onclick="loadPresets()">刷新</button></h1>
    <div class="row">
      <button onclick="saveFirstEmpty()">存到空位</button>
      <button onclick="saveCurrent()">存到当前位置</button>
    </div>
    <div class="sub" id="memInfo">读取中…</div>
    <div id="presets"></div>
  </div>
</section>

<!-- ============ 4. 静噪与扫描 ============ -->
<section class="page" id="sq">
  <div class="card">
    <h1>静噪</h1>
    <label>静噪模式</label>
    <div class="row">
      <button class="sm" onclick="sqm(0)" id="sq0">关</button>
      <button class="sm" onclick="sqm(1)" id="sq1">电位器</button>
      <button class="sm" onclick="sqm(2)" id="sq2">自动</button>
      <button class="sm" onclick="sqmFixed()" id="sq3">固定</button>
    </div>
    <label id="sqLvlLabel">固定静噪等级：<span id="sqLvlVal">20</span></label>
    <input id="sqLvl" type="range" min="0" max="100" value="20" onchange="sqmFixed(this.value)">
    <div class="row" style="margin-top:8px">
      <button onclick="cmd(st.autosquelch?'H0':'H1')" id="btnSQ">自动静噪</button>
      <button onclick="cmd(st.dx_scan?'J0':'J1')" id="btnDX">DX 扫描</button>
    </div>
  </div>
  <div class="card">
    <h1>扫描与 AF</h1>
    <label>FM 扫描灵敏度：<span id="sensVal">15</span></label>
    <input id="sens" type="range" min="1" max="30" value="15" onchange="cmd('I'+this.value)">
    <label>扫描驻留：<span id="holdVal">0.5</span> 秒</label>
    <input id="hold" type="range" min="0" max="30" value="0" onchange="cmd('K'+this.value)">
    <label>AF 交替频率</label>
    <div class="row">
      <button class="sm" onclick="cmd('~AF 0')" id="af0">关</button>
      <button class="sm" onclick="cmd('~AF 1')" id="af1">开(区域开)</button>
      <button class="sm" onclick="cmd('~AF 2')" id="af2">开(区域关)</button>
    </div>
  </div>
</section>

<!-- ============ 5. 系统 ============ -->
<section class="page" id="sys">
  <div class="card">
    <h1>RDS 行为</h1>
    <div class="row">
      <button class="sm" onclick="tg('rds_filter')" id="kRdsFilter">RDS 滤波</button>
      <button class="sm" onclick="tg('rds_pierrors')" id="kRdsPierr">PI 检错</button>
      <button class="sm" onclick="tg('rtbuffer')" id="kRtBuf">RT 原码</button>
      <button class="sm" onclick="tg('eontaswitch')" id="kEonTA">EON-TA</button>
      <button class="sm" onclick="tg('showrdserrors')" id="kRdsErr">显示错误</button>
    </div>
    <label>长台名显示</label>
    <select id="showlongps" onchange="set('showlongps',this.value)">
      <option value="0">关</option><option value="1">仅 LPS</option><option value="2">PS + LPS</option>
    </select>
  </div>
  <div class="card">
    <h1>显示设置（写入机器并断电保留）</h1>
    <label>屏幕亮度：<span id="contrastVal">50</span>%</label>
    <input id="contrast" type="range" min="1" max="100" value="50" onchange="set('contrast',this.value)">
    <div class="row" style="margin-top:6px">
      <button onclick="set('theme',255)">切换主题</button>
      <button class="sm" onclick="tg('showclock')" id="kClock">时钟</button>
    </div>
    <div class="sub" id="themeName">主题：—</div>
    <label>屏幕保护</label>
    <select id="screensaver" onchange="set('screensaver',this.value)">
      <option value="0">关</option><option value="1">1 分钟</option><option value="2">2 分钟</option><option value="3">5 分钟</option><option value="4">10 分钟</option>
    </select>
    <label>信号单位</label>
    <select id="unit" onchange="set('unit',this.value)">
      <option value="0">dBµV</option><option value="1">dBf</option><option value="2">dBm</option>
    </select>
    <div class="row">
      <button class="sm" onclick="tg('showmodulation')" id="kModul">调制条</button>
      <button class="sm" onclick="tg('touchrotating')" id="kRotate">触屏旋转</button>
    </div>
    <label>电池显示</label>
    <select id="batteryoptions" onchange="set('batteryoptions',this.value)">
      <option value="0">关</option><option value="1">电压</option><option value="2">百分比</option>
    </select>
  </div>
  <div class="card">
    <h1>网络与时钟</h1>
    <div class="kv"><span>Wi-Fi</span><b id="nWifi">—</b></div>
    <div class="kv"><span>IP 地址</span><b id="nIp">—</b></div>
    <div class="kv"><span>信号强度</span><b id="nRssi">—</b></div>
    <div class="kv"><span>NTP 同步</span><b id="nNtp">—</b></div>
    <div class="kv"><span>时钟 / 时区</span><b id="nClock">—</b></div>
    <div class="row" style="margin-top:8px"><button onclick="location.href='/'">打开收听日志 / CSV</button></div>
  </div>
</section>
</main>

<nav class="nav" id="nav">
  <button class="active" data-page="tune" onclick="showPage('tune')">调谐</button>
  <button data-page="scan" onclick="showPage('scan')">扫频</button>
  <button data-page="stn" onclick="showPage('stn')">台表</button>
  <button data-page="ssb" onclick="showPage('ssb')">SSB</button>
  <button data-page="audio" onclick="showPage('audio')">音频</button>
  <button data-page="mem" onclick="showPage('mem')">存储</button>
  <button data-page="sq" onclick="showPage('sq')">静噪</button>
  <button data-page="sys" onclick="showPage('sys')">系统</button>
</nav>

<script>
var st={freq_khz:0,freq_hz:0,fine_hz:0,band:'FM',demod:0,demod_name:'FM',ssb_active:false,text_active:false,text_shown:false,
  fine_active:false,air_fine_mode:false,ten_hz_active:false,finestep:false,bw_am_set:0,bw_am_label:'',bw_am_choices:'',
  agc_fast:false,nr:false,cw_pitch:700,cw_reverse:false,rtty_reverse:false,rtty_mode:0,rtty_shift:170,sam_side:0,
  decoded:'',decode_details:'',signal:'0.0',stereo:false,muted:false,volume_db:0,bandwidth:0,autosquelch:false,dx_scan:false};
var fmSteps=[10,50,100,200,1000],amSteps=[1,9,10,100],ssbSteps=[100,1000,10000,100000],si=2,ai=2,ssi=0,currentPage='tune';
var DEMODS=[[0,'AM'],[6,'SAM'],[1,'USB'],[2,'LSB'],[3,'NFM'],[4,'CW'],[5,'RTTY'],[8,'PSK'],[7,'WFM']];
var DEMOD_LABEL=['AM','USB','LSB','NFM','CW','RTTY','SAM','WFM','PSK'];
var stnData=null;
var scanData={active:false,done:0,total:0,am:false,start:87500,end:108000,step:100,points:[]};
var BW_OPTS=[[0,'自动'],[56000,'56 kHz'],[64000,'64 kHz'],[72000,'72 kHz'],[84000,'84 kHz'],[97000,'97 kHz'],[114000,'114 kHz'],[133000,'133 kHz'],[151000,'151 kHz'],[168000,'168 kHz'],[184000,'184 kHz'],[200000,'200 kHz'],[217000,'217 kHz'],[236000,'236 kHz'],[254000,'254 kHz'],[287000,'287 kHz'],[311000,'311 kHz'],[48000,'48 kHz'],[42000,'42 kHz'],[36000,'36 kHz'],[32000,'32 kHz'],[28000,'28 kHz']];
const $=function(id){return document.getElementById(id)};
function cmd(c){return fetch('/api/cmd',{method:'POST',body:new URLSearchParams({cmd:c})}).then(function(){setTimeout(poll,180)}).catch(function(){})}
function set(k,v){cmd('~SET '+k+' '+v)}
function tg(k){set(k,st[k]?'0':'1')}
function showPage(p){
  if(!$(p))p='tune';
  currentPage=p;
  document.querySelectorAll('.page').forEach(function(e){e.className='page'+(e.id===p?' active':'')});
  document.querySelectorAll('.nav>button').forEach(function(e){e.className=(e.dataset.page===p?'active':'')});
  if(location.hash!=='#'+p)history.replaceState(null,'','#'+p);
  window.scrollTo(0,0);
  if(p==='mem')loadPresets();
  if(p==='stn')renderStations();
  if(p==='scan'){drawScan();if(scanData.active)scanPoll()}
}
function scanPreset(s,e,t,am){
  $('scanStart').value=s;$('scanEnd').value=e;$('scanStep').value=t;
  scanData={active:false,done:0,total:0,am:!!am,start:s,end:e,step:t,points:[]};
  drawScan();
}
function scanToggle(){scanData.active?scanStop():scanStart()}
function scanStart(){
  var s=parseInt($('scanStart').value,10),e=parseInt($('scanEnd').value,10),t=parseInt($('scanStep').value,10);
  if(!(s>0&&e>s&&t>0)){alert('请检查起始 / 结束 / 步进');return}
  var am=s<40000;
  fetch('/api/scan',{method:'POST',body:new URLSearchParams({start:s,end:e,step:t,am:am?'1':'0'})})
    .then(function(r){if(!r.ok)throw 0;scanData={active:true,done:0,total:Math.floor((e-s)/t)+1,am:am,start:s,end:e,step:t,points:[]};drawScan();setTimeout(scanPoll,120)})
    .catch(function(){$('scanProg').textContent='扫频启动失败（范围过大或机器忙）'});
}
function scanStop(){
  fetch('/api/scan',{method:'POST',body:'stop=1'}).then(function(){setTimeout(scanPoll,120)}).catch(function(){});
}
function scanPoll(){
  fetch('/api/scan').then(function(r){return r.json()}).then(function(d){
    scanData=d;drawScan();
    if(d.active)setTimeout(scanPoll,250);
  }).catch(function(){});
}
function scanPick(ev){
  var d=scanData,p=d.points||[];if(!p.length)return;
  if(ev.preventDefault)ev.preventDefault();
  var c=$('scanCanvas'),r=c.getBoundingClientRect();
  var x=(ev.touches?ev.touches[0].clientX:ev.clientX)-r.left;
  var idx=Math.floor(x/r.width*(d.total||p.length));
  if(idx<0)idx=0;if(idx>=p.length)idx=p.length-1;
  cmd('T'+p[idx][0]);
}
function fitScanCanvas(){
  var c=$('scanCanvas');if(!c)return 1;
  var r=c.getBoundingClientRect();if(r.width<1||r.height<1)return 1;
  var dpr=Math.min(window.devicePixelRatio||1,2);
  var pw=Math.round(r.width*dpr),ph=Math.round(r.height*dpr);
  if(c.width!==pw||c.height!==ph){c.width=pw;c.height=ph}
  return dpr;
}
function drawScan(){
  var c=$('scanCanvas');if(!c)return;
  var dpr=fitScanCanvas(),ctx=c.getContext('2d');
  ctx.setTransform(dpr,0,0,dpr,0,0);
  var w=c.width/dpr,h=c.height/dpr,d=scanData,p=d.points||[];
  ctx.fillStyle='#0d1117';ctx.fillRect(0,0,w,h);
  var lo=0,hi=60,mn=999,mx=-999;
  for(var i=0;i<p.length;i++){var lv=p[i][1]/10;if(lv<mn)mn=lv;if(lv>mx)mx=lv}
  if(p.length){lo=Math.max(0,Math.floor((mn-6)/10)*10);hi=Math.max(50,Math.ceil((mx+6)/10)*10)}
  ctx.strokeStyle='#21262d';ctx.lineWidth=1;
  for(var g=1;g<4;g++){var gy=Math.round(h*g/4)+.5;ctx.beginPath();ctx.moveTo(0,gy);ctx.lineTo(w,gy);ctx.stroke()}
  var total=Math.max(1,d.total||p.length||1),barW=w/total;
  for(var j=0;j<p.length;j++){
    var v=p[j][1]/10,bh=Math.max(1,(v-lo)/(hi-lo)*(h-24));
    ctx.fillStyle=v>=35?'#58a6ff':(v>=22?'#2ea043':'#30363d');
    ctx.fillRect(j*barW,h-bh,Math.max(1,barW-0.4),bh);
  }
  if(d.total){
    var cur=(st.freq_khz-d.start)/d.step;
    if(cur>=0&&cur<d.total){var cx=cur*barW+barW/2;ctx.strokeStyle='#f0883e';ctx.beginPath();ctx.moveTo(cx,0);ctx.lineTo(cx,h);ctx.stroke()}
  }
  var fmt=function(k){return d.am?String(k):(k/1000).toFixed(1)};
  ctx.fillStyle='#8b949e';ctx.font='11px sans-serif';
  ctx.fillText(fmt(d.start),4,12);
  var mid=Math.round((d.start+d.end)/2/d.step)*d.step;
  ctx.textAlign='center';ctx.fillText(fmt(mid),w/2,12);
  ctx.textAlign='right';ctx.fillText(fmt(d.end),w-4,12);
  ctx.textAlign='left';
  $('scanAxis').textContent=fmt(d.start)+' – '+fmt(d.end)+' '+(d.am?'kHz':'MHz')+' · '+lo+'~'+hi+' dBµV';
  $('scanProg').textContent=d.active?('扫频中 '+d.done+' / '+d.total+' 点（'+(d.total?Math.round(d.done/d.total*100):0)+'%）'):
    (d.done?('完成 '+d.done+' 点 · 点击柱子调谐'):'点击柱子可直接调谐到该频点');
  $('btnScanGo').textContent=d.active?'停止扫频':'开始扫频';
}
function stnFreq(f10){return (f10/10).toFixed(1)}
function stnEsc(s){return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')}
function stnNowList(){
  if(!stnData||!stnData.stations)return[];
  var f10=Math.round(st.freq_khz/100),seen={},out=[];
  for(var i=0;i<stnData.stations.length;i++){
    var s=stnData.stations[i];
    if(s.f!==f10||seen[s.n])continue;
    seen[s.n]=1;
    out.push(s);
  }
  return out;
}
function stnLabel(s){return (stnData.cities[s.c-1]||'')+' '+s.n+(s.w&&s.w!=='市辖区'?' ('+s.w+')':'')}
function renderStations(){
  if(!stnData||!$('stnCity'))return;
  var city=parseInt($('stnCity').value||'0',10);
  var q=($('stnSearch').value||'').trim().toLowerCase();
  var list=stnData.stations.filter(function(s){
    if(city&&s.c!==city)return false;
    if(!q)return true;
    return stnFreq(s.f).indexOf(q)>=0||s.n.toLowerCase().indexOf(q)>=0||
      s.w.toLowerCase().indexOf(q)>=0||(stnData.cities[s.c-1]||'').toLowerCase().indexOf(q)>=0;
  });
  var now=stnNowList();
  $('stnNow').textContent=now.length?('当前 '+stnFreq(Math.round(st.freq_khz/100))+' MHz：'+now.map(stnLabel).join('；')):'当前频点无江苏名录台';
  $('stnCount').textContent='共 '+list.length+' 条'+(list.length>120?'（仅显示前 120 条）':'');
  var h='',n=Math.min(list.length,120);
  for(var i=0;i<n;i++){
    var s=list[i];
    h+='<div class="pitem" onclick="tuneStn('+s.f+')"><span class="pn">'+stnFreq(s.f)+'</span>'+
       '<span class="pf">'+stnEsc(s.n)+'<small>'+stnEsc(stnData.cities[s.c-1]+' '+s.w)+'</small></span></div>';
  }
  $('stnList').innerHTML=h;
}
function tuneStn(f10){cmd('T'+(f10*100));showPage('tune')}
function curStep(){return st.band==='FM'||st.band==='OIRT'?fmSteps[si]:amSteps[ai]}
function cycleStep(){
  if(st.band==='FM'||st.band==='OIRT'){si=(si+1)%fmSteps.length;$('stepBtn').textContent='步进 '+fmSteps[si]+' kHz'}
  else{ai=(ai+1)%amSteps.length;$('stepBtn').textContent='步进 '+amSteps[ai]+' kHz'}
}
function tune(dir){
  var f=st.freq_khz+dir*curStep();
  if(st.band==='AIR'){if(f<108000||f>137000)return}
  else if(st.band==='FM'||st.band==='OIRT'){if(f<65000||f>108500)return}
  else{if(f<150||f>30000)return}
  cmd('T'+Math.round(f));
}
function setFreq(){
  var v=parseFloat($('freqInput').value);if(!(v>0))return;
  var khz=(st.band==='FM'||st.band==='OIRT'||st.band==='AIR')?Math.round(v*1000):Math.round(v);
  cmd('T'+khz);$('freqInput').blur();
}
function setBand(b){cmd('~BAND '+b)}
function cycleSsbStep(){ssi=(ssi+1)%ssbSteps.length;$('ssbStepBtn').textContent='步进 '+ssbSteps[ssi]+' Hz'}
function ssbRange(){
  if(st.band==='AIR')return[108000000,137000000];
  if(st.band==='FM'||st.band==='OIRT')return[65000000,108500000];
  return[150000,30000000];
}
function tuneHz(hz){
  var r=ssbRange();hz=Math.round(hz/10)*10;
  if(hz<r[0])hz=r[0];if(hz>r[1])hz=r[1];
  if(st.band==='FM'||st.band==='OIRT'){cmd('T'+Math.round(hz/1000));return}
  var khz=Math.floor(hz/1000),fine=(hz-khz*1000)/10;
  cmd('~TUNE '+khz+' '+fine);
}
function ssbTune(dir){tuneHz((st.freq_hz||st.freq_khz*1000+st.fine_hz)+dir*ssbSteps[ssi])}
function fineNudge(units){tuneHz((st.freq_hz||st.freq_khz*1000+st.fine_hz)+units*10)}
function setSsbFreq(){
  var v=parseFloat($('ssbFreqInput').value);if(!(v>0))return;
  tuneHz(v*1000);$('ssbFreqInput').blur();
}
var lastDemodSig='',lastBwSig='';
function renderDemodButtons(){
  var sig=[st.band,st.demod,st.has_sam,st.has_tone_filter].join('|');
  if(sig===lastDemodSig)return;
  lastDemodSig=sig;
  var row=$('demodRow');row.innerHTML='';
  if(st.band==='FM'||st.band==='OIRT'){
    $('demodHint').textContent='FM 波段固定为 WFM；切到 SW 或 AIR 后可选 USB/LSB/CW/RTTY/PSK';
    var b=document.createElement('button');b.className='sm on';b.textContent='WFM (FM)';b.disabled=true;row.appendChild(b);
    return;
  }
  var list=[];
  DEMODS.forEach(function(d){
    var id=d[0];
    if((st.band==='LW'||st.band==='MW')&&id!==0&&id!==6)return;
    if(id===6&&!st.has_sam)return;
    if(id===8&&(!st.has_tone_filter||st.band==='AIR'))return;
    if(id===7&&st.band!=='AIR')return;
    list.push(d);
  });
  $('demodHint').textContent=st.band+' 波段可用 '+list.length+' 种解调模式 · 当前 '+(DEMOD_LABEL[st.demod]||st.demod_name);
  list.forEach(function(d){
    var b=document.createElement('button');b.className='sm'+(st.demod===d[0]?' on':'');b.textContent=d[1];
    b.onclick=function(){cmd('~DEMOD '+d[0])};row.appendChild(b);
  });
}
function renderAmBW(){
  var choices=(st.bw_am_choices||'').split(',').filter(Boolean);
  var sig=[st.band,st.demod,choices.join(','),st.bw_am_set].join('|');
  if(sig===lastBwSig)return;
  lastBwSig=sig;
  var row=$('bwAmRow');row.innerHTML='';
  $('bwAmLabel').textContent='滤波器带宽（'+(st.demod_name||'')+'）';
  if(!choices.length){row.innerHTML='<span class="sub">FM 波段请使用「调谐」页的 FM 带宽</span>';return}
  if(choices.length>6){
    var sel=document.createElement('select');sel.onchange=function(){cmd('~BWAM '+this.value)};
    choices.forEach(function(c,i){var op=document.createElement('option');op.value=i+1;op.textContent=c+' kHz';sel.appendChild(op)});
    sel.value=String(st.bw_am_set);row.appendChild(sel);
  }else{
    choices.forEach(function(c,i){
      var b=document.createElement('button');b.className='sm'+(st.bw_am_set===i+1?' on':'');
      b.textContent=c+' kHz';b.onclick=function(){cmd('~BWAM '+(i+1))};row.appendChild(b);
    });
  }
}
function vol(d){
  if(st.muted){cmd('Y'+Math.max(10,40+(st.volume_db+d)*10));return}
  var y=40+(st.volume_db+d)*10;
  if(y<40+st.volume_min*10||y>40+st.volume_max*10)return;
  cmd('Y'+y);
}
function mute(){cmd(st.muted?'Y'+Math.max(10,40+st.volume_db*10):'Y0')}
function sqm(m){cmd('~SQM '+m)}
function sqmFixed(v){cmd('~SQM '+(3+(v===undefined?parseInt($('sqLvl').value,10):parseInt(v,10))))}
function fillSelect(id,vals,labels){
  var el=$(id);if(!el||el.options.length)return;
  vals.forEach(function(v,i){var op=document.createElement('option');op.value=v;op.textContent=labels[i];el.appendChild(op)});
}
function presetText(p){
  var text;
  if(p.demod!==255&&p.fine&&(p.band==='SW'||p.band==='AIR')){
    text=(p.freq_khz+p.fine/100).toFixed(p.fine%10?2:1);
  }else{
    text=(p.band==='FM'||p.band==='OIRT'||p.band==='AIR')?(p.freq_khz/1000).toFixed(1):String(p.freq_khz);
  }
  return text+(p.ps?' '+p.ps:'');
}
function loadPresets(){
  return fetch('/api/presets').then(function(r){return r.json()}).then(function(list){
    var box=$('presets');box.innerHTML='';
    $('memInfo').textContent='已存 '+list.length+' 个频道 · 当前位置 '+(st.memorypos+1);
    if(!list.length){box.innerHTML='<span class="sub">暂无存储频道</span>';return}
    list.forEach(function(p){
      var d=document.createElement('div');d.className='pitem';
      var n=document.createElement('span');n.className='pn';n.textContent=(p.n+1)+'.';
      var tag=(p.demod!==255&&p.demod<=8&&p.demod!==0&&p.band!=='FM'&&p.band!=='OIRT')?DEMOD_LABEL[p.demod]+' ':'';
      var f=document.createElement('span');f.className='pf';f.textContent=p.band+'  '+tag+presetText(p);
      var b1=document.createElement('button');b1.className='sm'+(p.n===st.memorypos?' on':'');b1.textContent='调';b1.onclick=function(){cmd('~MEM '+p.n)};
      var b2=document.createElement('button');b2.className='sm';b2.textContent='存';b2.onclick=function(){confirmSave(p.n,p.freq_khz)};
      var b3=document.createElement('button');b3.className='sm';b3.textContent='删';b3.onclick=function(){if(confirm('删除第 '+(p.n+1)+' 个存储频道？'))cmd('~DEL '+p.n).then(loadPresets)};
      d.appendChild(n);d.appendChild(f);d.appendChild(b1);d.appendChild(b2);d.appendChild(b3);box.appendChild(d);
    });
  }).catch(function(){$('presets').innerHTML='<span class="sub">读取失败</span>'});
}
function confirmSave(n,old){if(old&&!confirm('覆盖第 '+(n+1)+' 个存储频道？'))return;cmd('~SAVE '+n).then(loadPresets)}
function saveCurrent(){confirmSave(st.memorypos,presetList[st.memorypos]?presetList[st.memorypos].freq_khz:0)}
var presetList=[];
function saveFirstEmpty(){
  fetch('/api/presets').then(function(r){return r.json()}).then(function(list){
    presetList=list;var used={};list.forEach(function(p){used[p.n]=1});
    for(var i=0;i<99;i++){if(!used[i]){confirmSave(i,0);return}}
    alert('99 个存储频道已满');
  });
}
function render(){
  var isAM=st.band==='LW'||st.band==='MW'||st.band==='SW';
  var isMHz=!isAM;
  var fineOn=st.fine_active||st.air_fine_mode;
  $('fval').textContent=isMHz?(st.freq_hz/1000000).toFixed(fineOn?3:2):
    (st.freq_khz+(fineOn?st.fine_hz/1000:0)).toFixed(fineOn&&st.fine_hz?(st.fine_hz%100?2:1):0);
  $('funit').textContent=isMHz?'MHz':'kHz';
  $('tband').textContent=st.band;
  $('tdemod').textContent=st.demod_name||'FM';
  $('tstereo').textContent=isAM?'单声道':(st.stereo?'立体声':'单声道');
  $('tstereo').className='tag'+(st.stereo?' green':'');
  $('tsig').textContent=st.signal+' dBµV';
  $('tbw').textContent=isAM?((st.bw_am_label||'—')+' kHz'):(st.bandwidth?st.bandwidth+' kHz':'自动');
  $('trds').textContent=(st.text_active&&st.text_shown)?'解码':(st.rds?'RDS':'—');
  $('trds').className='tag'+((st.rds||(st.text_active&&st.text_shown))?' on':'');
  var s=parseFloat(st.signal)||0;
  $('sbar').style.width=Math.max(3,Math.min(100,s/60*100))+'%';
  $('tps').textContent=(st.text_active&&st.text_shown)?(st.decode_details||(st.decoded||'').replace(/\n/g,' ')):
    ((st.ps?('PS: '+st.ps):'')+(st.pty?('  PTY: '+st.pty):'')+(st.pi?('  PI: '+st.pi):'')+(st.ta?'  [TA]':''));
  var nowStns=(st.band==='FM'||st.band==='OIRT')?stnNowList():[];
  var stnTxt=nowStns.length?nowStns.slice(0,2).map(stnLabel).join('；')+(nowStns.length>2?' …':''):'';
  $('tstation').textContent=stnTxt;
  $('tnowStn').textContent=stnTxt?('江苏台名：'+stnTxt):'';
  if(currentPage==='stn'&&stnData){
    $('stnNow').textContent=nowStns.length?('当前 '+stnFreq(Math.round(st.freq_khz/100))+' MHz：'+nowStns.map(stnLabel).join('；')):'当前频点无江苏名录台';
  }
  $('trt').textContent=st.text_active?'':(st.rt||'');
  $('tqual').textContent='WAM '+st.wam+' · USN '+st.usn+' · CN '+st.cn+' · BW '+st.bw_raw+' · 静噪 '+st.squelch;
  $('tvol').textContent=(st.muted?'静音  ':'')+st.volume_db+' dB';
  $('bAIR').style.display=st.air_available?'':'none';
  $('btnMute').className=st.muted?'on':'';
  $('btnMute').textContent=st.muted?'取消静音':'静音';
  $('btnDX').className=st.dx_scan?'on':'';
  $('btnSQ').className=st.autosquelch?'on':'';
  $('bwSel').value=String(st.bandwidth);
  renderDemodButtons();renderAmBW();
  $('ssbTuneCard').style.display=isAM||st.band==='AIR'?'':'none';
  $('fineFreq').textContent=((st.freq_hz||st.freq_khz*1000)/1000).toFixed(st.band==='AIR'?5:3)+' kHz · '+(st.demod_name||'');
  $('samOpts').style.display=st.demod===6?'':'none';
  $('cwOpts').style.display=st.demod===4?'':'none';
  $('rttyOpts').style.display=st.demod===5?'':'none';
  $('btnZero').style.display=(st.demod===4||st.demod===8)&&st.has_tone_filter?'':'none';
  $('btnAgcFast').style.display=st.ssb_active?'':'none';
  $('btnNr').style.display=isAM||st.band==='AIR'?'':'none';
  $('decodeCard').style.display=st.text_shown?'':'none';
  $('decodedText').textContent=st.decoded||'（等待解码…）';
  $('decodeDetails').textContent=st.decode_details||'';
  $('cwPitch').value=String(st.cw_pitch);
  Array.prototype.forEach.call(document.querySelectorAll('button.sm.on'),function(e){if(!e.closest('#presets'))e.className='sm'});
  var ids=[['b'+st.band],['m'+st.stereo_mode],['d'+(st.deemphasis===0?'Auto':st.deemphasis===1?'50':'75')],
           ['g'+(st.ims?'0':'1')+(st.eq?'0':'1')],['a'+st.agc],['z'+st.antenna],['af'+st.af],
           ['sq'+Math.min(3,st.squelch_mode)],
           ['kSoftFM',st.softmutefm],['kSoftAM',st.softmuteam],['kRdsFilter',st.rds_filter],
           ['kRdsPierr',st.rds_pierrors],['kRtBuf',st.rtbuffer],['kEonTA',st.eontaswitch],
           ['kRdsErr',st.showrdserrors],['kClock',st.showclock],['kModul',st.showmodulation],
           ['kRotate',st.touchrotating],
           ['btnAgcFast',st.agc_fast],['btnNr',st.nr],['btnFineStep',st.finestep],
           ['btnCwRev',st.cw_reverse],['btnRttyRev',st.rtty_reverse],
           ['sam'+st.sam_side,true],['rm'+st.rtty_mode,true]];
  for(var i=0;i<ids.length;i++)if(ids[i][1]===true)$(ids[i][0]).className='sm on';
  $('sens').value=st.scan_sens;$('sensVal').textContent=st.scan_sens;
  $('hold').value=st.scan_hold;$('holdVal').textContent=st.scan_hold===0?'0.5':st.scan_hold;
  $('sqLvl').value=st.squelch_level;$('sqLvlVal').textContent=st.squelch_level;
  $('fmnb').value=String(st.fmnb);$('amnb').value=String(st.amnb);
  $('hcl').value=st.highcutlevel;$('hclVal').textContent=st.highcutlevel;
  $('hco').value=String(st.highcutoffset);$('stl').value=String(st.stereolevel);$('stlVal').textContent=st.stereolevel;
  $('feedback').value=String(st.audiofeedback);
  $('contrast').value=st.contrast;$('contrastVal').textContent=st.contrast;
  $('themeName').textContent='主题：'+st.theme_name;
  $('screensaver').value=String(st.screensaver);$('unit').value=String(st.unit);
  $('batteryoptions').value=String(st.batteryoptions);$('showlongps').value=String(st.showlongps);
  $('nWifi').textContent=st.wifi_active?'已连接':'未连接';
  $('nIp').textContent=st.wifi_ip||'—';
  $('nRssi').textContent=st.wifi_active?(st.wifi_rssi+' dBm'):'—';
  $('nNtp').textContent=st.ntp_updated?'已同步':'未同步';
  $('nClock').textContent=(st.clock||'--:--')+'  '+(st.utc_offset||'');
}
async function poll(){
  try{st=Object.assign(st,await (await fetch('/api/status')).json());render()}catch(e){}
  setTimeout(poll,600);
}
(function(){
  var nb=[];var nl=['关'];for(var i=50;i<=150;i+=10){nb.push(i);nl.push(i+'%')}
  fillSelect('fmnb',[0].concat(nb),nl);fillSelect('amnb',[0].concat(nb),nl);
  var sb=[0],sl=['关'];for(var j=30;j<=60;j+=5){sb.push(j);sl.push(j+' dBµV')}
  fillSelect('stl',sb,sl);
  var hb=[0],hl=['关'];for(var k=20;k<=60;k+=5){hb.push(k);hl.push(k+' dBµV')}
  fillSelect('hco',hb,hl);
  var sel=$('bwSel');BW_OPTS.forEach(function(o){var op=document.createElement('option');op.value=o[0];op.textContent=o[1];sel.appendChild(op)});
  window.addEventListener('orientationchange',function(){setTimeout(function(){if(currentPage==='scan')drawScan()},250)});
  window.addEventListener('resize',function(){if(currentPage==='scan')drawScan()});
  var hash=(location.hash||'#tune').slice(1);showPage(hash);
  poll();fetch('/api/presets').then(function(r){return r.json()}).then(function(l){presetList=l}).catch(function(){});
  fetch('/api/stations').then(function(r){return r.json()}).then(function(d){
    stnData=d;
    var sel=$('stnCity'),op=document.createElement('option');op.value='0';op.textContent='全省（13 市）';sel.appendChild(op);
    d.cities.forEach(function(c,i){var o=document.createElement('option');o.value=String(i+1);o.textContent=c;sel.appendChild(o)});
    renderStations();render();
  }).catch(function(){$('stnCount').textContent='台名表加载失败'});
})();
</script></body></html>)HTML";

#endif
