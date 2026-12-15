
// Copyright (c) 2016-2026 John Seamons, ZL4VO/KF6VO
// Copyright (c) 2026 Christoph Mayer, DL1CH

var fft_a = { KRAS:1, NOVO:2, KHAB:3, REVD:4, SEYD:5, MULT:6 };

var fft = {
   ext_name: 'FFT',     // NB: must match fft.c:fft_ext.name
   first_time: true,

   dataH: 200,
   dataW: 1024,
   dataT_integ: 1024,
   dataT_wf: 1024 + 300,               // including peaks table
   ctrlW: 285,
   ctrlW_alpha: 525,
   ctrlH: 275,
   ctrlH_alpha: 320,

   update_interval: 0,
   passband_mode_altered: false,
   
   cmd_e: { FFT:0, CLEAR:1 },

   func: 0,
   func_e: { OFF:-1, WF:0, INTEG:1 },
   // NB: waterfall (WF) is now computed client-side from the audio/IQ sample stream,
   // so the server FFT tap runs only for integrate (run = -1 keeps it off otherwise)
   run: [ -1, -1, 2 ],
   func_s: [ 'waterfall', 'integrate' ],

   // high-resolution client-side FFT waterfall
   hrw_size_s: [ '1k', '2k', '4k', '8k', '16k' ],
   hrw_size_v: [ 1024, 2048, 4096, 8192, 16384 ],
   hrw_size_i: 2,       // 4096 default

   hrw_zoom_s: [ 'x1', 'x2', 'x4', 'x8', 'x16' ],
   hrw_zoom_i: 0,       // display (CSS) zoom, centered

   hrw_overlap_s: [ 'none', '2x', '4x', '8x' ],
   hrw_overlap_v: [ 1, 2, 4, 8 ],
   hrw_overlap_i: 1,    // 2x = 50% overlap default

   hrw_decim_s: [ 'off', '2', '4', '8', '16', '32', '64' ],
   hrw_decim_v: [ 1, 2, 4, 8, 16, 32, 64 ],
   hrw_decim_i: 0,      // decimation ahead of the FFT (zoom FFT)

   hrw: {
      init: false,
      dynload: {},

      iq: false,        // stream format at last setup
      comp: false,
      lsb: false,

      fft_size: 0,      // number of input samples (complex pairs when iq) per FFT frame
      hop: 0,           // fft_size / overlap
      nbins: 0,         // computed bins: fft_size (cplx) or fft_size/2 (real)
      draw_w: 0,        // canvas backing width: min(nbins, displayed px), peak-decimated
      scale: 0,         // power normalization (window-sum based, independent of fft_size)

      offt: null,
      win: null,
      i_re: null, i_im: null,
      o_re: null, o_im: null,

      ring_re: null,    // ring buffer of the most recent fft_size samples
      ring_im: null,
      ring_w: 0,
      ring_filled: 0,
      nnew: 0,          // samples since last frame, compared against hop
      nframe: 0,

      dB: null,         // last line, byte-encoded dB (255 + dB, clamped 0..255)
      logp: null,       // last line, float dB (10*log10) for sub-bin peak interpolation

      // click-to-track peak monitors (absolute RF Hz; see fft_hrw_tracks_*)
      tracks: [],
      track_sel: -1,    // selected track index, or -1
      track_max: 16,    // practical MW multi-offset / parallel-carrier work
      track_colors: [
         '#ffeb3b', '#69f0ae', '#ff9800', '#40c4ff', '#ea80fc', '#ffffff',
         '#ff5252', '#b2ff59', '#ffd740', '#18ffff', '#ff80ab', '#eeeeee',
         '#a1887f', '#80cbc4', '#ce93d8', '#c5e1a5'
      ],
      // constant-velocity Kalman on RF Hz (see fft_hrw_tracks_update):
      // prominence gating was too brittle for real carriers between bins
      track_qa: 0.02,     // continuous white-accel process noise (Hz/s^2)^2
      track_r_bins: 0.2,  // measurement σ in bins (parabolic peak on Hann)
      track_gate_s: 4,    // accept peak if |innov| < gate_s * sqrt(S)
      track_fdot_max: 2,  // clamp |ḟ| (Hz/s); avoids runaway coast when unlocked
      track_lost_n: 40,   // consecutive missed associations before state = lost
      track_click_px: 12, // click acquires nearest local max within this many CSS px

      // decimation ahead of the FFT (zoom FFT)
      decim: 1,         // decimation factor at last setup
      cplx: false,      // FFT input is complex: iq stream, or real stream after mixing
      f_mix: 0,         // audio frequency mixed down to 0 Hz (passband center)
      mix_ph: 0,        // NCO phase accumulator
      mix_dph: 0,       // NCO phase increment per input sample
      stages: null,     // cascade of halfband decimate-by-2 stages
      HB: null,         // shared halfband filter coefficients
      scr_re: null,     // scratch: packet converted to float, then decimated in place
      scr_im: null,

      // DC removal (see fft_hrw_frame): slow EMA of per-frame weighted means
      dc_re: 0,
      dc_im: 0,
      dc_init: false,
      dc_alpha: 0,      // per-frame EMA gain, set in setup: DC_BW/overlap
      DC_BW: 0.2,       // notch width = DC_BW/(2*pi) =~ 0.03 bins, all settings

      // autoscale statistics (see fft_hrw_autoscale_cb): histogram of the
      // byte-encoded dB values of recent lines, exponentially forgotten
      hist: null,
      hist_n: 0,        // total counts in hist
      hist_frames: 0,   // lines accumulated (same forgetting as hist)

      MAX_VAL: 32767,
   },

   pre: -1,
   pre_none: 0,
   pre_ALPHA: 1,
   pre_JJY40: 2,
   pre_RTZ: 3,
   pre_WWVB_MSF_JJY60: 4,
   pre_RBU: 5,
   pre_BPC: 6,
   pre_DCF77: 7,
	pre_s: [
	   'none',
		'Alpha (RSDN-20)',
		'40 JJY',
		'50 RTZ',
		'60 WWVB/MSF/JJY',
		'200/3 RBU',
		'68.5 BPC',
		'77.5 DCF77'
	],

   itime: 10,
   maxdb: -30,
   mindb: -115,
   
   wf_canvas_i: 0,
   wf_canvas: null,
   wf1_canvas: null,
   wf2_canvas: null,
   actual_line: 0,

   integ_canvas: null,
   integ_w: 1024,
   integ_th: 200,
   integ_hdr: 12,
   integ_h: 0,
   integ_yo: 0,
   integ_bins: 0,
   integ_bino: 0,
   integ_draw: false,
   integ_last_freq: 0,
   integ_last_offset: 0,
   integ_dbl: 0,     // vertical line doubling (or more)

   info_canvas: null,

   alpha_stations: [ 'Krasnodar 38\u00B0E', 'Novosibirsk 84\u00B0E', 'Khabarovsk 136\u00B0E', 'Revda 34\u00B0E', 'Seyda 62\u00B0E' ],
   alpha_station_colors: [ 'yellow', 'red', 'lime', 'cyan', 'magenta' ],

   alpha_sched: {
      0: [	'F1',		   'F4/5',	   'F2',		   'F3/p'	   ],
      1: [	11.9,		   12.09,	   12.65,	   14.88		   ],    // F5 is really 12.04 and F3p is slightly different from F3
      2: [	true,		   false,	   false,	   false		   ],
      3: [	fft_a.NOVO,	0,			   fft_a.REVD,	fft_a.KRAS	],
      4: [	fft_a.SEYD,	fft_a.REVD,	fft_a.NOVO,	fft_a.KHAB	],
      5: [	fft_a.KRAS,	fft_a.SEYD,	fft_a.KHAB,	fft_a.NOVO	],
      6: [	fft_a.KHAB,	0,			   fft_a.KRAS,	fft_a.MULT	],
      7: [	fft_a.REVD,	0,			   0,			   fft_a.SEYD	],
      8: [	0,			   0,			   fft_a.SEYD,	fft_a.REVD	]
   },
};

function FFT_main()
{
	ext_switch_to_client(fft.ext_name, fft.first_time, fft_recv);		// tell server to use us (again)
	if (!fft.first_time) {
		fft_controls_setup();
	} else {
      fft.integ_h = fft.integ_th - fft.integ_hdr;
	}
	fft.first_time = false;
}

function fft_clear()
{
	ext_send('SET clear');
	fft.integ_draw = false;
	var w = fft.integ_w, h = fft.integ_h, th = fft.integ_th;

	fft.actual_line = h - 1;
	fft.wf_canvas_i = 0;
	fft.wf_canvas = fft.wf1_canvas;
	var top = -h+1 + fft.integ_hdr;

   // NB: canvas backing width may exceed integ_w in the high-res waterfall mode
   fft.wf1_canvas.ctx.clearRect(0, 0, fft.wf1_canvas.width, h);
	fft.wf1_canvas.top = top;
	fft.wf1_canvas.style.top = px(top);

   fft.wf2_canvas.ctx.clearRect(0, 0, fft.wf2_canvas.width, h);
	fft.wf2_canvas.top = top;
	fft.wf2_canvas.style.top = px(top);

	var c = fft.integ_canvas.ctx;
	if (fft.func == fft.func_e.WF) {
      c.clearRect(0, 0, w, th);    // header redrawn by fft_hrw_scale() below
	} else {
      c.fillStyle = 'mediumBlue';
      c.fillRect(0, 0, w, th);
	}
   
	c = fft.info_canvas.ctx;
	c.fillStyle = '#575757';
	c.fillRect(0, 0, 256, 280);
	
	var left = w3_el('id-fft-controls-left');
	var right = w3_el('id-fft-controls-right');

	if (fft.pre == fft.pre_ALPHA) {
		ext_set_controls_width_height(fft.ctrlW_alpha, fft.ctrlH_alpha);
		w3_inline_percent_set(left, 49.9);
		w3_inline_percent_set(right, 49.9);
		fft_alpha();
		w3_show(left);
	} else {
		ext_set_controls_width_height(fft.ctrlW, (fft.func == fft.func_e.WF)? fft.ctrlH_alpha : fft.ctrlH);
		w3_inline_percent_set(left, 0);
		w3_inline_percent_set(right, 100);
		if (fft.func == fft.func_e.WF) {
		   fft_hrw_scale();     // draws its own header incl. frequency ticks
		} else {
		   var f = ext_get_freq();
		   fft_marker((f/1e3).toFixed(2), false, f);
		}
		w3_hide(left);
	}

	fft_hrw_reset();
   ext_send('SET run='+ fft.run[fft.func+1]);
}

// detect when frequency or offset has changed and adjust display
function fft_update()
{
	var freq = ext_get_freq();
	var offset = freq - ext_get_carrier_freq();
	
	if (freq != fft.integ_last_freq || offset != fft.integ_last_offset) {
		// retune / passband move: drop peak locks (absolute RF context changed)
		if (fft.hrw.tracks.length) {
			fft.hrw.tracks = [];
			fft.hrw.track_sel = -1;
			fft.hrw.peaks_html = '';
			fft_hrw_peaks_render();
		}
		fft_clear();
		//console.log('freq/offset change');
		fft.integ_last_freq = freq;
		fft.integ_last_offset = offset;
	}
}

function fft_marker(txt, left, f)
{
	// draw frequency markers on FFT canvas
	var c = fft.integ_canvas.ctx;
	var pxphz = fft.integ_w / ext_sample_rate();
	
	txt = left? (txt + '\u25BC') : ('\u25BC'+ txt);
	c.font = '12px Verdana';
	c.fillStyle = 'white';
	var carrier = ext_get_carrier_freq();
	var car_off = f - carrier;
	var dpx = car_off * pxphz;
	var halfw_tri = c.measureText('\u25BC').width/2 - (left? -1:2);
	var tx = Math.round((fft.integ_w/2-1) + dpx + (left? (-c.measureText(txt).width + halfw_tri) : (-halfw_tri)));
	c.fillText(txt, tx, 10);
	//console.log('MKR='+ txt +' car='+ carrier +' f='+ f +' pxphz='+ pxphz +' coff='+ car_off +' dpx='+ dpx +' tx='+ tx);
}

function fft_mousedown(evt)
{
	//event_dump(evt, 'FFT');
	if (fft.func == fft.func_e.WF) {
	   fft_hrw_click(evt);
	   return;
	}
	var y = (evt.clientY? evt.clientY : (evt.offsetY? evt.offsetY : evt.layerY)) - fft.integ_yo;
	if (y < 0 || y >= fft.integ_h) return;
	var bin = Math.round(y / fft.integ_dbl);
	if (bin < 0 || bin > fft.integ_bins) return;
	fft.integ_bino = Math.round((fft.integ_bino + bin) % fft.integ_bins);
	//console.log('FFT y='+ y +' bino='+ fft.integ_bino +'/'+ fft.integ_bins);
}

////////////////////////////////
// high-resolution client-side FFT waterfall
//
// Unlike the integrate function (which displays the server's fixed 1024-bin FFT tap)
// the waterfall is computed here in the browser directly from the audio/IQ sample
// stream delivered on the SND websocket. This allows an arbitrary, user-selectable
// FFT resolution and overlapping FFTs. Pipeline modeled on wf_audio_FFT() in
// openwebrx.js which uses the same Ooura FFT package.
//
// Design note, full-bandwidth analysis independent of the demod mode:
// the extension sees the post-demodulator output of the user's own SND stream,
// so in real modes (AM/SSB/CW) only the passband is visible. Getting the full
// channel bandwidth as IQ regardless of demod mode would require one of:
//   1) a second SND connection in IQ mode (kiwirecorder-style) -- rejected,
//      because each FFT user would silently occupy two of the limited rx slots;
//   2) a server-side pre-demod IQ tap forwarded on the extension data stream
//      (C++ change, no extra rx slot; would also benefit other extensions);
//   3) forcing the channel to IQ and demodulating client-side -- not worth
//      reimplementing AM/SSB/AGC/squelch in the browser.
// Option 2 is the clean long-term solution if the need arises. Until then the
// decimation feature below centers on the passband in real modes, and IQ mode
// provides the full channel bandwidth.
////////////////////////////////

function fft_hrw_reset()
{
   var h = fft.hrw;
   h.ring_w = h.ring_filled = h.nnew = 0;
   h.mix_ph = 0;
   h.dc_re = h.dc_im = 0; h.dc_init = false;
   if (h.hist) h.hist.fill(0);
   h.hist_n = h.hist_frames = 0;
   if (h.stages) h.stages.forEach(function(st) { st.nbuf = fft.hrw.HB.length - 1; st.buf_re.fill(0); st.buf_im.fill(0); });
}

// halfband lowpass for decimate-by-2 (cutoff srate/4): Blackman-windowed sinc,
// every second tap is zero except the center (0.5), so a 63-tap filter costs
// only 17 multiplies per component per output sample
function fft_hrw_hb_design()
{
   var T = 63, c = (T-1)/2;
   var h = new Float32Array(T);
   var sum = 0, i, d;
   for (i = 0; i < T; i++) {
      d = i - c;
      var sinc = d? (Math.sin(Math.PI * d / 2) / (Math.PI * d)) : 0.5;
      var win = 0.42 - 0.5 * Math.cos(2*Math.PI * i / (T-1)) + 0.08 * Math.cos(4*Math.PI * i / (T-1));
      h[i] = sinc * win;
      sum += h[i];
   }
   for (i = 0; i < T; i++) h[i] /= sum;    // unity DC gain
   return h;
}

function fft_hrw_hb_stage()
{
   var T = fft.hrw.HB.length;
   return {
      // T-1 samples of zeroed history followed by appended input
      // (leftover after processing is at most T+1 samples)
      buf_re: new Float32Array(T+1 + 2048),
      buf_im: new Float32Array(T+1 + 2048),
      nbuf: T-1
   };
}

// halfband decimate-by-2: append n input samples, return the number of output
// samples written (in-place output into the input arrays is safe)
function fft_hrw_decim2(st, in_re, in_im, n, out_re, out_im)
{
   var hb = fft.hrw.HB, T = hb.length, c = (T-1)/2;
   var i, j, k;
   for (i = 0; i < n; i++) { st.buf_re[st.nbuf + i] = in_re[i]; st.buf_im[st.nbuf + i] = in_im[i]; }
   st.nbuf += n;
   var br = st.buf_re, bi = st.buf_im;
   var nout = 0;
   for (j = 0; j + T <= st.nbuf; j += 2) {
      var sr = 0.5 * br[j+c], si = 0.5 * bi[j+c];
      for (k = 0; k < T; k += 2) {     // odd-offset taps are zero
         var w = hb[k];
         sr += w * br[j+k]; si += w * bi[j+k];
      }
      out_re[nout] = sr; out_im[nout] = si;
      nout++;
   }
   // keep the unconsumed tail (incl. T-1 history) at the buffer start
   var nkeep = st.nbuf - j;
   br.copyWithin(0, j, st.nbuf);
   bi.copyWithin(0, j, st.nbuf);
   st.nbuf = nkeep;
   return nout;
}

// audio frequency mixed to 0 Hz ahead of the decimator: the passband center
// for real modes (user positions the zoomed span by adjusting the passband),
// 0 (= the tuned carrier) for IQ mode
function fft_hrw_mix_freq(iq)
{
   if (iq) return 0;
   var pb = ext_get_passband();
   return Math.abs(pb.low + pb.high) / 2;
}

function fft_hrw_setup(iq, comp)
{
   var h = fft.hrw;
   var i;
   var n = h.fft_size = fft.hrw_size_v[fft.hrw_size_i];
   h.hop = Math.round(n / fft.hrw_overlap_v[fft.hrw_overlap_i]);
   h.dc_alpha = h.DC_BW * h.hop / n;   // = DC_BW/overlap (see fft_hrw_frame)

   // decimation ahead of the FFT (zoom FFT): mix the band of interest to 0 Hz,
   // decimate by 2^k with cascaded halfband lowpass stages, then run the normal
   // (complex) FFT at the reduced sample rate. The same FFT size then spans
   // srate/decim, improving resolution to srate/(decim*fft_size) Hz/bin.
   var decim = h.decim = fft.hrw_decim_v[fft.hrw_decim_i];
   var cplx = h.cplx = (iq || decim > 1);    // real input becomes complex after mixing
   if (decim > 1) {
      if (!h.HB) h.HB = fft_hrw_hb_design();
      h.stages = [];
      for (i = 1; i < decim; i <<= 1) h.stages.push(fft_hrw_hb_stage());
      h.f_mix = fft_hrw_mix_freq(iq);
      h.mix_dph = 2*Math.PI * h.f_mix / ext_sample_rate();
   } else {
      h.stages = null;
      h.f_mix = h.mix_dph = 0;
   }
   if (!h.scr_re) { h.scr_re = new Float32Array(2048); h.scr_im = new Float32Array(2048); }

   if (cplx) {
      // NB: ooura32 "size" counts scalar floats, so a transform of n complex samples is FFT(2n)
      h.offt = ooura32.FFT(n*2, { "type":"complex", "radix":4 });
      h.i_re = new Float32Array(n);
      h.i_im = new Float32Array(n);
      h.o_re = new Float32Array(n);
      h.o_im = new Float32Array(n);
      h.ring_re = new Float32Array(n);
      h.ring_im = new Float32Array(n);
      h.nbins = n;         // full span: srate/decim centered on carrier (IQ) or passband center
   } else {
      h.offt = ooura32.FFT(n, { "type":"real", "radix":4 });
      h.i_re = ooura32.scalarArrayFactory(h.offt);
      h.i_im = null;
      h.o_re = ooura32.vectorArrayFactory(h.offt);
      h.o_im = ooura32.vectorArrayFactory(h.offt);
      h.ring_re = new Float32Array(n);
      h.ring_im = null;
      h.nbins = n/2;       // positive audio frequencies: 0 .. srate/2
   }

   // Hanning window; normalize power by the window coherent gain so the dB values
   // are independent of the FFT size: a full-scale tone reads 0 dBFS.
   // complex tone: |X_peak| = A * sum_w; real tone: |X_peak| = A * sum_w / 2
   h.win = new Float32Array(n);
   var sum_w = 0;
   for (i = 0; i < n; i++) {
      h.win[i] = 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / (n-1));
      sum_w += h.win[i];
   }
   h.win_sum = sum_w;
   h.scale = (iq? 1.0 : 4.0) / (sum_w * sum_w * h.MAX_VAL * h.MAX_VAL);

   h.dB = new Uint8Array(h.nbins);
   h.logp = new Float32Array(h.nbins);
   if (!h.hist) h.hist = new Uint32Array(256);
   h.iq = iq;
   h.comp = comp;
   h.init = true;
   fft_hrw_reset();
   // absolute-RF tracks survive size/decim/zoom changes; widen KF uncertainty
   h.tracks.forEach(function(t) {
      t.lost_n = 0;
      t.state = 'pending';
      t.kf_f = t.rfHz;
      t.kf_fdot = 0;
      t.kf_p00 = Math.max(t.kf_p00 || 1, 4);
      t.kf_p01 = 0;
      t.kf_p11 = Math.max(t.kf_p11 || 0.25, 1);
   });
   h.peaks_html = '';    // force Peaks table redraw (pending markers)
   fft_hrw_canvases();
   // old lines have a different frequency mapping (mode or FFT size changed)
   [fft.wf1_canvas, fft.wf2_canvas].forEach(function(cv) {
      cv.ctx.clearRect(0, 0, cv.width, cv.height);
   });
   fft_hrw_status();
   fft_hrw_scale();
   fft_hrw_peaks_render();
   console.log('FFT hrw_setup fft_size='+ n +' hop='+ h.hop +' nbins='+ h.nbins +' iq='+ iq +' comp='+ comp +
      ' decim='+ decim + ((decim > 1 && !iq)? (' f_mix='+ h.f_mix):''));
}

// resize the waterfall canvas backing store to the displayed width
//
// NB: never draw more columns than are displayed: browsers minify a too-wide
// canvas with an area filter that dims a 1-bin-wide carrier towards invisibility
// (or drops it entirely at default filter quality). Instead the dB line is
// peak-decimated into draw_w columns in fft_hrw_frame(), so narrow carriers
// stay at full brightness. The full-resolution line is kept in hrw.dB for the
// tooltip and autoscale.
function fft_hrw_canvases()
{
   var h = fft.hrw;
   h.draw_w = Math.min(h.nbins, fft.integ_w << fft.hrw_zoom_i);
   [fft.wf1_canvas, fft.wf2_canvas].forEach(function(cv) {
      if (cv.width != h.draw_w || !cv.im || cv.im.width != h.draw_w) {
         cv.width = h.draw_w;    // NB: resets canvas content
         cv.im = cv.ctx.createImageData(h.draw_w, 1);
      }
   });
   fft_hrw_apply_zoom();
}

// display zoom: the backing canvas (draw_w wide) is CSS-scaled up to
// integ_w * zoom CSS px and centered; scaling is always >= 1:1 (see above)
function fft_hrw_apply_zoom()
{
   var z = 1 << fft.hrw_zoom_i;
   var w = fft.integ_w * z;
   var left = -(w - fft.integ_w) / 2;
   [fft.wf1_canvas, fft.wf2_canvas].forEach(function(cv) {
      cv.style.width = px(w);
      // NB: must pin the CSS height, else the browser preserves the backing-store
      // aspect ratio and collapses the displayed height when width >> integ_w
      cv.style.height = px(cv.height);
      cv.style.left = px(left);
   });
}

// visible RF frequency range of the waterfall display (Hz), accounting for
// stream format (IQ = full span centered on carrier, real = one sideband),
// decimation ahead of the FFT and the centered display zoom
function fft_hrw_freq_range()
{
   var srate = ext_sample_rate();
   var carrier = ext_get_carrier_freq();
   var iq = ext_is_IQ_or_stereo_curmode();
   var lsb = ext_mode(cur_mode).LSB_SAL;
   var decim = fft.hrw_decim_v[fft.hrw_decim_i];
   var lo, span;
   if (decim > 1) {
      // zoom FFT: srate/decim span centered on the mixed-down frequency
      var f_mix = fft_hrw_mix_freq(iq);
      var center = iq? carrier : (lsb? (carrier - f_mix) : (carrier + f_mix));
      span = srate / decim;
      lo = center - span/2;
   } else
   if (iq) {
      lo = carrier - srate/2; span = srate;
   } else
   if (lsb) {
      lo = carrier - srate/2; span = srate/2;    // displayed reversed: left = lower RF freq
   } else {
      lo = carrier; span = srate/2;
   }
   var z = 1 << fft.hrw_zoom_i;
   var vis_span = span / z;
   var vis_lo = lo + (span - vis_span) / 2;
   return { lo:vis_lo, span:vis_span, full_lo:lo, full_span:span };
}

// frequency scale in the 12 px header band of the overlay canvas
function fft_hrw_scale()
{
   if (!isDefined(cur_mode)) return;
   var c = fft.integ_canvas.ctx;
   var w = fft.integ_w, hdr = fft.integ_hdr, th = fft.integ_th;
   // full clear so peak-marker strokes from prior frames do not trail
   c.clearRect(0, 0, w, th);
   c.fillStyle = 'mediumBlue';
   c.fillRect(0, 0, w, hdr);

   var r = fft_hrw_freq_range();
   if (!r.span || !isFinite(r.span)) return;

   // tick step: nice number giving ~6 labeled ticks
   var step = r.span / 6;
   var pow10 = Math.pow(10, Math.floor(Math.log(step) / Math.LN10));
   var mant = step / pow10;
   step = ((mant >= 5)? 5 : (mant >= 2)? 2 : 1) * pow10;

   var step_kHz = step / 1e3;
   var decimals = Math.max(0, Math.ceil(-Math.log(step_kHz) / Math.LN10));

   c.font = '10px Verdana';
   c.fillStyle = 'white';
   c.strokeStyle = 'white';
   var f = Math.ceil(r.lo / step) * step;
   for (; f <= r.lo + r.span; f += step) {
      var x = Math.round((f - r.lo) / r.span * w);
      c.fillRect(x, hdr-4, 1, 4);
      var txt = (f/1e3).toFixed(decimals);
      var tw = c.measureText(txt).width;
      var tx = x - tw/2;
      if (tx < 1) tx = 1;
      if (tx + tw > w-1) tx = w-1 - tw;
      c.fillText(txt, tx, 8);
   }
   // minor ticks
   var minor = step / 5;
   for (f = Math.ceil(r.lo / minor) * minor; f <= r.lo + r.span; f += minor) {
      var xm = Math.round((f - r.lo) / r.span * w);
      c.fillRect(xm, hdr-2, 1, 2);
   }
   fft_hrw_markers_draw();
}

function fft_hrw_bin_level(b)
{
   var h = fft.hrw;
   return h.logp? h.logp[b] : (h.dB[b] - 255);
}

// map display x (CSS px in the integ_w-wide overlay) to the strongest full-res
// bin in that pixel column; returns { bin, rfHz, dB, r, bpp } or null
function fft_hrw_peak_at_x(x)
{
   var h = fft.hrw;
   if (!h.init || !h.dB) return null;
   var r = fft_hrw_freq_range();
   if (!r.span || !isFinite(r.span)) return null;
   var freq = r.lo + (x / fft.integ_w) * r.span;
   var bpp = (r.span / r.full_span) * h.nbins / fft.integ_w;
   var b = Math.round((freq - r.full_lo) / r.full_span * (h.nbins-1));
   var b_lo = w3_clamp(Math.round(b - bpp/2), 0, h.nbins-1);
   var b_hi = w3_clamp(Math.round(b + bpp/2), 0, h.nbins-1);
   var bm = b_lo;
   for (b = b_lo+1; b <= b_hi; b++)
      if (fft_hrw_bin_level(b) > fft_hrw_bin_level(bm)) bm = b;
   return { bin:bm, rfHz: fft_hrw_rf_from_bin(bm), dB: fft_hrw_bin_level(bm), r:r, bpp:bpp };
}

// click / hover: take the column max, then snap to the nearest local maximum
// within ±track_click_px so a click slightly beside a carrier still locks it
function fft_hrw_peak_near_x(x)
{
   var h = fft.hrw;
   var pk = fft_hrw_peak_at_x(x);
   if (!pk || !h.logp || h.nframe < 1) return pk;
   var search = Math.max(4, Math.ceil(pk.bpp * h.track_click_px));
   var b0 = pk.bin;
   var b_lo = w3_clamp(b0 - search, 1, h.nbins-2);
   var b_hi = w3_clamp(b0 + search, 1, h.nbins-2);
   var best = -1, best_v = -1e9, b, v, dist, best_dist = 1e9;
   for (b = b_lo; b <= b_hi; b++) {
      v = h.logp[b];
      if (v < h.logp[b-1] || v < h.logp[b+1]) continue;    // local max only
      dist = Math.abs(b - b0);
      // prefer stronger peaks; for equal level, prefer closer to the click column
      if (v > best_v + 0.25 || (Math.abs(v - best_v) <= 0.25 && dist < best_dist)) {
         best = b; best_v = v; best_dist = dist;
      }
   }
   if (best < 0) return pk;     // no local max nearby: keep column max
   return { bin:best, rfHz: fft_hrw_rf_from_bin(best), dB: best_v, r:pk.r, bpp:pk.bpp };
}

function fft_hrw_rf_from_bin(bin)
{
   var h = fft.hrw;
   var r = fft_hrw_freq_range();
   return r.full_lo + bin / (h.nbins-1) * r.full_span;
}

function fft_hrw_bin_from_rf(rfHz)
{
   var h = fft.hrw;
   var r = fft_hrw_freq_range();
   return (rfHz - r.full_lo) / r.full_span * (h.nbins-1);
}

// three-point parabolic peak on float log-power; returns { rfHz, dB, bin, delta }
function fft_hrw_interp_peak(k)
{
   var h = fft.hrw;
   var L = h.logp;
   var dB = L[k];
   var delta = 0;
   if (k > 0 && k < h.nbins-1) {
      var denom = L[k-1] - 2*L[k] + L[k+1];
      if (denom !== 0) {
         delta = 0.5 * (L[k-1] - L[k+1]) / denom;
         if (!isFinite(delta) || Math.abs(delta) > 0.5) delta = 0;
      }
      // interpolate level at the fractional bin (quadratic through the three points)
      dB = L[k] - 0.25 * (L[k-1] - L[k+1]) * delta;
   }
   var r = fft_hrw_freq_range();
   var rfHz = r.full_lo + (k + delta) / (h.nbins-1) * r.full_span;
   return { rfHz:rfHz, dB:dB, bin:k, delta:delta };
}

function fft_hrw_tooltip(evt)
{
   var el = w3_el('id-fft-hrw-tt');
   if (!el) return;
   var h = fft.hrw;
   if (fft.func != fft.func_e.WF || !h.init) { w3_hide(el); return; }

   var xy = w3_canvas_event_xy(evt, fft.integ_canvas);
   var x = xy.x, y = xy.y;
   if (x < 0 || x >= fft.integ_w || y < 0) { w3_hide(el); return; }

   var pk = fft_hrw_peak_near_x(x);
   if (!pk) { w3_hide(el); return; }
   var freq = pk.rfHz;
   var dB = pk.dB;
   // refine with parabolic fit when float log-power is available
   if (h.logp && h.nframe > 0) {
      var ip = fft_hrw_interp_peak(pk.bin);
      freq = ip.rfHz;
      dB = ip.dB;
   }
   var decimals = (pk.r.full_span / h.nbins < 1)? 4 : 3;
   var s = (freq/1e3).toFixed(decimals) +' kHz '+ dB.toFixed(1) +' dB';

   el.innerHTML = s;
   el.style.left = px((x < fft.integ_w - 130)? (x+12) : (x-130));
   el.style.top = px(w3_clamp(y, fft.integ_hdr, fft.integ_th - 20));
   w3_show_block(el);
}

function fft_hrw_tooltip_leave()
{
   var el = w3_el('id-fft-hrw-tt');
   if (el) w3_hide(el);
}

// click near a peak: add a monitored track (Shift-click replaces the selected one)
function fft_hrw_click(evt)
{
   var h = fft.hrw;
   if (fft.func != fft.func_e.WF) return;
   if (evt.button != null && evt.button !== 0) return;    // left button only
   if (!h.init || !h.logp) {
      fft_hrw_peaks_msg('FFT not ready yet');
      return;
   }
   if (h.nframe < 1) {
      fft_hrw_peaks_msg('Waiting for first FFT line\u2026');
      return;
   }

   var xy = w3_canvas_event_xy(evt, fft.integ_canvas);
   var x = xy.x, y = xy.y;
   // ignore clicks in the frequency header / outside the waterfall
   if (x < 0 || x >= fft.integ_w || y < fft.integ_hdr || y >= fft.integ_th) return;

   var pk = fft_hrw_peak_near_x(x);
   if (!pk) return;
   var ip = fft_hrw_interp_peak(pk.bin);
   var replace = evt.shiftKey && h.track_sel >= 0 && h.track_sel < h.tracks.length;

   if (!replace && h.tracks.length >= h.track_max) {
      // drop the oldest track when full so a new measurement always works
      h.tracks.shift();
      if (h.track_sel > 0) h.track_sel--;
      else if (h.track_sel === 0) h.track_sel = -1;
   }

   var t = {
      rfHz: ip.rfHz,
      baselineHz: ip.rfHz,   // frequency at click; Δf = rfHz - baselineHz
      lastDb: ip.dB,
      state: 'ok',
      lost_n: 0,
      color: h.track_colors[(replace? h.track_sel : h.tracks.length) % h.track_colors.length],
      kf_f: ip.rfHz,
      kf_fdot: 0,
      kf_p00: 1,             // Hz^2
      kf_p01: 0,
      kf_p11: 0.25           // (Hz/s)^2
   };
   if (replace) {
      // keep color of the replaced row
      t.color = h.tracks[h.track_sel].color;
      h.tracks[h.track_sel] = t;
   } else {
      h.tracks.push(t);
      h.track_sel = h.tracks.length - 1;
   }
   h.track_ui_ms = 0;     // force immediate panel/marker refresh
   h.peaks_html = '';
   fft_hrw_peaks_render();
   fft_hrw_scale();
   if (evt.preventDefault) evt.preventDefault();
}

function fft_hrw_peaks_msg(msg)
{
   var el = w3_el('id-fft-peaks-body');
   if (!el) return;
   fft.hrw.peaks_html = '';
   el.innerHTML = '<tr><td colspan="7" class="fft-peak-empty"></td></tr>';
   // textContent: msg is ours today; keep it safe if that ever changes
   var td = el.querySelector('td');
   if (td) td.textContent = msg;
}

// constant-velocity predict: state [f, fdot], continuous white-accel Q
function fft_hrw_kf_predict(t, dt, qa)
{
   var f = t.kf_f + t.kf_fdot * dt;
   var p00 = t.kf_p00, p01 = t.kf_p01, p11 = t.kf_p11;
   var dt2 = dt * dt, dt3 = dt2 * dt, dt4 = dt2 * dt2;
   t.kf_f = f;
   t.kf_p00 = p00 + 2 * dt * p01 + dt2 * p11 + qa * dt4 / 4;
   t.kf_p01 = p01 + dt * p11 + qa * dt3 / 2;
   t.kf_p11 = p11 + qa * dt2;
}

function fft_hrw_kf_update(t, z, R)
{
   var S = t.kf_p00 + R;
   if (S <= 0) return 0;
   var K0 = t.kf_p00 / S;
   var K1 = t.kf_p01 / S;
   var y = z - t.kf_f;
   var p00 = t.kf_p00, p01 = t.kf_p01, p11 = t.kf_p11;
   t.kf_f += K0 * y;
   t.kf_fdot += K1 * y;
   t.kf_p00 = (1 - K0) * p00;
   t.kf_p01 = (1 - K0) * p01;
   t.kf_p11 = p11 - K1 * p01;
   if (t.kf_p00 < 1e-6) t.kf_p00 = 1e-6;
   if (t.kf_p11 < 1e-8) t.kf_p11 = 1e-8;
   return y;
}

// peak in [k_lo,k_hi]: prefer local max near k0, else strongest bin (no prom gate)
function fft_hrw_track_measure(k_lo, k_hi, k0)
{
   var h = fft.hrw;
   var k, best = -1, best_score = -1e9, score, vmax = -1e9, kmax = k_lo;
   for (k = k_lo; k <= k_hi; k++) {
      if (h.logp[k] > vmax) { vmax = h.logp[k]; kmax = k; }
      if (h.logp[k] < h.logp[k-1] || h.logp[k] < h.logp[k+1]) continue;
      score = h.logp[k] - 0.15 * Math.abs(k - k0);
      if (score > best_score) { best_score = score; best = k; }
   }
   if (best < 0) best = kmax;
   return fft_hrw_interp_peak(best);
}

function fft_hrw_tracks_update()
{
   var h = fft.hrw;
   if (!h.init || !h.logp || !h.tracks.length || h.nbins < 3) return;
   var r = fft_hrw_freq_range();
   if (!r.full_span || !isFinite(r.full_span)) return;
   var hz_bin = r.full_span / (h.nbins - 1);
   var srate = ext_sample_rate() / h.decim;
   var dt = (srate > 0 && h.hop > 0)? (h.hop / srate) : 0.05;
   var R = (h.track_r_bins * hz_bin) * (h.track_r_bins * hz_bin);
   var fdot_max = h.track_fdot_max;
   // search ±max(2 Hz, 4 bins, ~gate), capped so fine bins stay local
   var search_hz = Math.max(2, 4 * hz_bin);
   var search_bins = Math.max(3, Math.ceil(search_hz / hz_bin));
   if (search_bins > 32) search_bins = 32;
   var i, t, k0, k_lo, k_hi, ip, innov, S, gate, hit, f_prev;

   for (i = 0; i < h.tracks.length; i++) {
      t = h.tracks[i];
      if (t.kf_f == null || !isFinite(t.kf_f)) {
         t.kf_f = t.rfHz; t.kf_fdot = 0;
         t.kf_p00 = 1; t.kf_p01 = 0; t.kf_p11 = 0.25;
      }

      if (t.kf_f < r.full_lo || t.kf_f > r.full_lo + r.full_span) {
         t.state = 'oos';
         t.kf_fdot = 0;
         t.rfHz = t.kf_f;
         continue;
      }

      // predict only while associated; on miss/lost freeze f (no velocity coast)
      // so an unlocked track cannot run off the waterfall
      f_prev = t.kf_f;
      if (t.state === 'ok' || t.state === 'pending') {
         fft_hrw_kf_predict(t, dt, h.track_qa);
         if (t.kf_fdot > fdot_max) t.kf_fdot = fdot_max;
         else if (t.kf_fdot < -fdot_max) t.kf_fdot = -fdot_max;
      } else {
         t.kf_fdot = 0;
         t.kf_p00 += 0.5 * hz_bin * hz_bin;
      }

      k0 = Math.round(fft_hrw_bin_from_rf(t.kf_f));
      k_lo = w3_clamp(k0 - search_bins, 1, h.nbins-2);
      k_hi = w3_clamp(k0 + search_bins, 1, h.nbins-2);
      if (k_lo > k_hi) {
         t.lost_n++;
         if (t.lost_n >= h.track_lost_n) t.state = 'lost';
         t.kf_f = f_prev; t.kf_fdot = 0; t.rfHz = t.kf_f;
         continue;
      }
      ip = fft_hrw_track_measure(k_lo, k_hi, k0);

      S = t.kf_p00 + R;
      gate = h.track_gate_s * Math.sqrt(Math.max(S, 1e-12));
      if (gate < 2 * hz_bin) gate = 2 * hz_bin;
      if (gate > search_bins * hz_bin) gate = search_bins * hz_bin;
      innov = ip.rfHz - t.kf_f;
      hit = isFinite(innov) && Math.abs(innov) <= gate;

      if (hit) {
         fft_hrw_kf_update(t, ip.rfHz, R);
         if (t.kf_fdot > fdot_max) t.kf_fdot = fdot_max;
         else if (t.kf_fdot < -fdot_max) t.kf_fdot = -fdot_max;
         t.lastDb = ip.dB;
         t.lost_n = 0;
         t.state = 'ok';
      } else {
         // undo the predict step: hold last locked frequency
         t.kf_f = f_prev;
         t.kf_fdot = 0;
         t.kf_p00 += hz_bin * hz_bin;
         t.lost_n++;
         if (t.lost_n >= h.track_lost_n) t.state = 'lost';
      }
      t.rfHz = t.kf_f;
   }
   // throttle DOM + overlay redraw: tracking runs every FFT frame
   var now = Date.now();
   if (!h.track_ui_ms || now - h.track_ui_ms >= 100) {
      h.track_ui_ms = now;
      fft_hrw_peaks_render();
      fft_hrw_scale();
   }
}

function fft_hrw_markers_draw()
{
   var h = fft.hrw;
   if (fft.func != fft.func_e.WF || !h.init || !fft.integ_canvas) return;
   var c = fft.integ_canvas.ctx;
   var r = fft_hrw_freq_range();
   if (!r.span || !isFinite(r.span)) return;
   var hdr = fft.integ_hdr, th = fft.integ_th, w = fft.integ_w;
   var i, t, x;

   // clear previous marker strokes below the header labels: redraw scale first
   // when called from tracks_update alone; here only draw overlays on header+body
   for (i = 0; i < h.tracks.length; i++) {
      t = h.tracks[i];
      if (t.rfHz < r.lo || t.rfHz > r.lo + r.span) continue;
      x = Math.round((t.rfHz - r.lo) / r.span * w) + 0.5;
      c.strokeStyle = t.color;
      c.globalAlpha = (t.state === 'ok')? 0.9 : 0.35;
      c.beginPath();
      c.moveTo(x, 0);
      c.lineTo(x, th);
      c.stroke();
      // triangle in the header
      c.globalAlpha = 1;
      c.fillStyle = t.color;
      c.beginPath();
      c.moveTo(x, hdr);
      c.lineTo(x-4, hdr-6);
      c.lineTo(x+4, hdr-6);
      c.closePath();
      c.fill();
      if (i === h.track_sel) {
         c.strokeStyle = 'white';
         c.strokeRect(x-5, 1, 10, hdr-2);
      }
   }
   c.globalAlpha = 1;
}

function fft_hrw_freq_decimals()
{
   var h = fft.hrw;
   if (!h.init || h.nbins < 2) return 3;
   var r = fft_hrw_freq_range();
   var hzbin = r.full_span / (h.nbins - 1);
   if (hzbin < 0.1) return 4;
   if (hzbin < 1) return 4;
   return 3;
}

// Δf is in Hz; decimals follow bin width (not the kHz column's digit count)
function fft_hrw_df_decimals()
{
   var h = fft.hrw;
   if (!h.init || h.nbins < 2) return 2;
   var r = fft_hrw_freq_range();
   var hzbin = r.full_span / (h.nbins - 1);
   if (hzbin < 0.1) return 4;
   if (hzbin < 1) return 3;
   return 2;
}

// ḟ (kf_fdot) in Hz/s — usually small; 3 decimals = 1 mHz/s
function fft_hrw_fdot_decimals()
{
   return 3;
}

// signed value with a fixed-width sign so '+' and '−' do not shift the column
function fft_hrw_fmt_signed(v, decimals)
{
   var sign = (v >= 0)? '+' : '\u2212';   // U+2212 minus sign ≈ same advance as '+'
   return '<span class="fft-sign">'+ sign +'</span>'+ Math.abs(v).toFixed(decimals);
}

// kHz with decimal-point alignment (integer part right, fraction left)
function fft_hrw_fmt_freq_kHz(rfHz, decimals)
{
   var s = (rfHz / 1e3).toFixed(decimals);
   var dot = s.indexOf('.');
   if (dot < 0) return '<span class="fft-freq-int">'+ s +'</span>';
   return '<span class="fft-freq-int">'+ s.slice(0, dot) +'</span>' +
          '<span class="fft-freq-frac">'+ s.slice(dot) +'</span>';
}

// Peaks table is refreshed ~10 Hz while tracking; inline onclick on the × is
// unreliable because innerHTML replacement aborts the click. Delegate from the
// persistent <tbody> on mousedown instead.
function fft_hrw_peaks_bind()
{
   var el = w3_el('id-fft-peaks-body');
   if (!el || el._fft_peaks_bound) return;
   el._fft_peaks_bound = true;
   el.addEventListener('mousedown', fft_hrw_peaks_pointer_cb, true);
}

function fft_hrw_peaks_pointer_cb(ev)
{
   if (ev.button != null && ev.button !== 0) return;
   var node = ev.target;
   var body = ev.currentTarget;
   while (node && node !== body) {
      if (node.classList && node.classList.contains('fft-peak-x')) {
         if (ev.preventDefault) ev.preventDefault();
         if (ev.stopPropagation) ev.stopPropagation();
         fft_hrw_peak_del_cb(node.getAttribute('data-i'));
         return;
      }
      if (node.tagName === 'TR' && node.classList && node.classList.contains('id-fft-peak-row')) {
         fft_hrw_peak_sel_cb(node.getAttribute('data-i'));
         return;
      }
      node = node.parentNode;
   }
}

function fft_hrw_peaks_render()
{
   var el = w3_el('id-fft-peaks-body');
   if (!el) return;
   fft_hrw_peaks_bind();
   var h = fft.hrw;
   var dec = fft_hrw_freq_decimals();
   var ddec = fft_hrw_df_decimals();
   var fdec = fft_hrw_fdot_decimals();
   var rows = '';
   var i, t, d_base, fdot, st, cls;

   for (i = 0; i < h.tracks.length; i++) {
      t = h.tracks[i];
      d_base = t.rfHz - t.baselineHz;    // Hz
      fdot = (t.kf_fdot != null && isFinite(t.kf_fdot))? t.kf_fdot : 0;
      st = (t.state === 'ok')? '' : ((t.state === 'oos')? 'oos' : (t.state === 'pending')? '…' : 'lost');
      cls = 'id-fft-peak-row' + ((i === h.track_sel)? ' fft-peak-sel' : '');
      rows +=
         '<tr class="'+ cls +'" data-i="'+ i +'">' +
            '<td><span class="fft-peak-swatch" style="background:'+ t.color +'"></span></td>' +
            '<td class="fft-peak-freq">'+ fft_hrw_fmt_freq_kHz(t.rfHz, dec) +'</td>' +
            '<td class="fft-peak-num">'+ t.lastDb.toFixed(1) +'</td>' +
            '<td class="fft-peak-num" title="Drift since lock, in Hz">'+ fft_hrw_fmt_signed(d_base, ddec) +'</td>' +
            '<td class="fft-peak-num" title="Kalman drift rate, Hz/s">'+ fft_hrw_fmt_signed(fdot, fdec) +'</td>' +
            '<td class="fft-peak-st">'+ st +'</td>' +
            '<td><button type="button" class="fft-peak-x" data-i="'+ i +'" title="Remove">&times;</button></td>' +
         '</tr>';
   }
   if (!rows)
      rows = '<tr><td colspan="7" class="fft-peak-empty">Click a peak to track it<br>Shift-click replaces selection</td></tr>';
   if (rows !== h.peaks_html) {
      h.peaks_html = rows;
      el.innerHTML = rows;
   }
   var n_el = w3_el('id-fft-peaks-count');
   if (n_el) n_el.textContent = h.tracks.length? (h.tracks.length +'/'+ h.track_max) : '';
}

function fft_hrw_peak_sel_cb(i)
{
   fft.hrw.track_sel = +i;
   fft.hrw.peaks_html = '';    // force row highlight refresh
   fft_hrw_peaks_render();
   fft_hrw_scale();
}

function fft_hrw_peak_del_cb(i)
{
   var h = fft.hrw;
   i = +i;
   if (i < 0 || i >= h.tracks.length) return;
   h.tracks.splice(i, 1);
   if (h.track_sel === i) h.track_sel = -1;
   else if (h.track_sel > i) h.track_sel--;
   h.peaks_html = '';          // force DOM refresh after delete
   fft_hrw_peaks_render();
   fft_hrw_scale();
}

function fft_hrw_peaks_clear_cb()
{
   fft.hrw.tracks = [];
   fft.hrw.track_sel = -1;
   fft.hrw.peaks_html = '';
   fft_hrw_peaks_render();
   fft_hrw_scale();
}

function fft_hrw_status()
{
   var h = fft.hrw;
   var el = w3_el('id-fft-hrw-status');
   if (!el || !h.init || h.nbins < 2 || !h.draw_w) return;
   // Derived results only (menus already show size / overlap / decim):
   // Hz/bin = full_span/(nbins-1); updates/s = (fs/decim)/hop.
   var r = fft_hrw_freq_range();
   var hzbin = r.full_span / (h.nbins - 1);
   var fs_fft = ext_sample_rate() / h.decim;
   var lps = (h.hop > 0)? (fs_fft / h.hop) : 0;
   var shown = h.nbins / h.draw_w;
   el.innerHTML = h.nbins.toUnits({precision:0}) +' bins, '+
      hzbin.toFixed((hzbin < 0.1)? 3 : (hzbin < 10)? 2:1) +' Hz/bin, '+
      lps.toFixed((lps < 1)? 2 : (lps < 10)? 1:0) +' /s'+
      (h.iq? ', IQ':'') +
      ((shown > 1.01)? (', '+ shown.toFixed(0) +':1 shown'):'');
}

// append one (possibly complex) sample to the ring buffer, interleaving frame
// processing so that an append run larger than the hop size still produces
// correctly offset (not duplicated) overlapping frames; nnew counts samples
// only after the initial buffer fill, so per-sample checking emits the first
// frame exactly at fill and thereafter one frame per hop
function fft_hrw_ring(re, im)
{
   var h = fft.hrw;
   var n = h.fft_size;
   h.ring_re[h.ring_w] = re;
   if (h.cplx) h.ring_im[h.ring_w] = im;
   h.ring_w++; if (h.ring_w == n) h.ring_w = 0;
   if (h.ring_filled < n) {
      h.ring_filled++;
      if (h.ring_filled == n) { fft_hrw_frame(); h.nnew = 0; }
   } else {
      h.nnew++;
      if (h.nnew >= h.hop) { fft_hrw_frame(); h.nnew = 0; }
   }
}

// called from audio_recv() (via ext.js) with each decoded SND packet:
// real modes: samps int16 mono samples; IQ/stereo modes: samps int16 interleaved I,Q
function fft_audio_data_cb(data, samps)
{
   if (fft.func != fft.func_e.WF || !isDefined(cur_mode)) return;
   if (!kiwi_load_js_polled(fft.hrw.dynload, 'pkgs/js/Ooura_FFT32.js')) return;

   var h = fft.hrw;
   var i;
   var iq = ext_is_IQ_or_stereo_curmode();
   if (!h.init || iq != h.iq || audio_compression != h.comp)
      fft_hrw_setup(iq, audio_compression);
   h.lsb = ext_mode(cur_mode).LSB_SAL;

   var ns = iq? (samps/2) : samps;     // complex pairs count as one sample

   if (h.decim > 1) {
      // zoom FFT: mix the selected band to 0 Hz, cascade of halfband
      // decimate-by-2 stages, then the ring/FFT runs at srate/decim
      var re = h.scr_re, im = h.scr_im;
      if (iq) {
         for (i = 0; i < ns; i++) { re[i] = data[2*i]; im[i] = data[2*i+1]; }
      } else if (h.f_mix) {
         var ph = h.mix_ph, dph = h.mix_dph;
         for (i = 0; i < ns; i++) {
            re[i] = data[i] * Math.cos(ph);
            im[i] = -data[i] * Math.sin(ph);
            ph += dph;
         }
         h.mix_ph = ph % (2*Math.PI);
      } else {
         for (i = 0; i < ns; i++) { re[i] = data[i]; im[i] = 0; }
      }
      var nd = ns;
      for (i = 0; i < h.stages.length; i++)
         nd = fft_hrw_decim2(h.stages[i], re, im, nd, re, im);
      for (i = 0; i < nd; i++) fft_hrw_ring(re[i], im[i]);
   } else {
      var step = iq? 2:1;
      for (i = 0; i < samps; i += step)
         fft_hrw_ring(data[i], iq? data[i+1] : 0);
   }
   
   if (h.nframe == 3) fft_hrw_autoscale_cb();
}

function fft_hrw_frame()
{
   var h = fft.hrw;
   var j, re, im, pwr, dB;
   var n = h.fft_size;
   h.nframe++;

   // DC removal: a residual hardware/rounding DC offset shows as a sharp line
   // at 0 Hz when Hz/bin is small. Subtract a DC estimate formed by a slow
   // exponential moving average of the per-frame window-weighted means,
   // operating on the post-decimation samples at the FFT input rate.
   // A constant offset converges exactly (the 0 Hz line vanishes), but a real
   // carrier even a fraction of a bin away from 0 Hz rotates in phase from
   // frame to frame and averages OUT of the estimate, so it is neither removed
   // nor split. The per-frame EMA gain dc_alpha = DC_BW/overlap compensates
   // the frame rate, giving a notch of DC_BW/(2*pi) =~ 0.03 bins and a
   // settling time of ~5 FFT lengths for ALL fft_size/decim/overlap settings
   // (per-frame mean subtraction would instead notch the full Hann mainlobe,
   // +/- 2 bins, and distort/split near-DC carriers). Only a signal well
   // inside a hundredth of the displayed span of 0 Hz is affected; tuning a
   // few Hz off moves any wanted carrier out of the notch.
   var mean_re = 0, mean_im = 0;
   var idx = h.ring_w;
   for (j = 0; j < n; j++) {
      mean_re += h.ring_re[idx] * h.win[j];
      if (h.cplx) mean_im += h.ring_im[idx] * h.win[j];
      idx++; if (idx == n) idx = 0;
   }
   mean_re /= h.win_sum; mean_im /= h.win_sum;
   if (!h.dc_init) {
      h.dc_re = mean_re; h.dc_im = mean_im; h.dc_init = true;
   } else {
      h.dc_re += h.dc_alpha * (mean_re - h.dc_re);
      h.dc_im += h.dc_alpha * (mean_im - h.dc_im);
   }

   // ring holds exactly the last n samples, oldest at ring_w
   idx = h.ring_w;
   if (h.cplx) {
      for (j = 0; j < n; j++) {
         h.i_re[j] = (h.ring_re[idx] - h.dc_re) * h.win[j];
         h.i_im[j] = (h.ring_im[idx] - h.dc_im) * h.win[j];
         idx++; if (idx == n) idx = 0;
      }
      h.offt.fft(h.offt, h.i_re.buffer, h.i_im.buffer, h.o_re.buffer, h.o_im.buffer);
   } else {
      for (j = 0; j < n; j++) {
         h.i_re[j] = (h.ring_re[idx] - h.dc_re) * h.win[j];
         idx++; if (idx == n) idx = 0;
      }
      h.offt.fft(h.offt, h.i_re.buffer, h.o_re.buffer, h.o_im.buffer);
   }

   var nbins = h.nbins;
   var logp;
   if (h.cplx) {
      // fftshift: DC at display center, same bin mapping as wf_audio_FFT();
      // decimated real modes are reversed for LSB so the display remains
      // RF-frequency oriented (left = lower RF frequency)
      var half = n/2;
      var rev = h.lsb && !h.iq;
      for (j = 0; j < n; j++) {
         re = h.o_re[j]; im = h.o_im[j];
         pwr = re*re + im*im;
         logp = 10.0 * Math.log10(pwr * h.scale + 1e-30);
         dB = Math.round(255 + logp);
         if (dB < 0) dB = 0; else if (dB > 255) dB = 255;
         var si = (j < half)? (half + j) : (j - half);
         var di = rev? (n-1 - si) : si;
         h.dB[di] = dB;
         h.logp[di] = logp;
      }
   } else {
      // audio frequencies 0..srate/2; reversed for LSB-family modes so the
      // display remains RF-frequency oriented (left = lower RF frequency)
      for (j = 0; j < nbins; j++) {
         re = h.o_re[j]; im = h.o_im[j];
         pwr = re*re + im*im;
         logp = 10.0 * Math.log10(pwr * h.scale + 1e-30);
         dB = Math.round(255 + logp);
         if (dB < 0) dB = 0; else if (dB > 255) dB = 255;
         var di2 = h.lsb? (nbins-1 - j) : j;
         h.dB[di2] = dB;
         h.logp[di2] = logp;
      }
   }

   if (h.tracks.length) fft_hrw_tracks_update();

   // accumulate the autoscale histogram (see fft_hrw_autoscale_cb); halving
   // both counts and the frame counter keeps a sliding, exponentially
   // forgotten window of the most recent ~32..64 lines
   var hist = h.hist;
   for (j = 0; j < nbins; j++) hist[h.dB[j]]++;
   h.hist_n += nbins;
   h.hist_frames++;
   if (h.hist_frames >= 64) {
      h.hist_n = 0;
      for (j = 0; j < 256; j++) { hist[j] >>= 1; h.hist_n += hist[j]; }
      h.hist_frames >>= 1;
   }

   // peak-decimate the full-resolution dB line into the draw_w-wide canvas
   // (max per column, not average, so single-bin carriers stay full brightness);
   // 1:1 copy when nbins <= draw_w
   var fc = fft.wf_canvas;
   var c = fc.ctx;
   var m = fc.im;
   var dw = h.draw_w;
   for (var x = 0; x < dw; x++) {
      var b0 = Math.floor(x * nbins / dw);
      var b1 = Math.floor((x+1) * nbins / dw);
      var v = h.dB[b0];
      for (var b = b0+1; b < b1; b++)
         if (h.dB[b] > v) v = h.dB[b];
      var color = waterfall_color_index_max_min(v, fft.maxdb, fft.mindb);
      m.data[x*4+0] = color_map_r[color];
      m.data[x*4+1] = color_map_g[color];
      m.data[x*4+2] = color_map_b[color];
      m.data[x*4+3] = 0xff;
   }
   c.putImageData(m, 0, fft.actual_line);
   fft.actual_line--;
   fft.wf1_canvas.style.top = px(fft.wf1_canvas.top++);
   fft.wf2_canvas.style.top = px(fft.wf2_canvas.top++);

   if (fft.actual_line < 0) {
      var hgt = fft.integ_h;
      fft.wf_canvas_i ^= 1;
      fft.wf_canvas = fft.wf_canvas_i? fft.wf2_canvas : fft.wf1_canvas;
      fc = fft.wf_canvas;
      fc.top = -hgt+1 + fft.integ_hdr;
      fc.style.top = px(fc.top);
      fft.actual_line = hgt - 1;
   }
}

// percentile autoscale of the max/min dB sliders from the most recent line
// (same approach as the main waterfall: noise = 50th percentile, signal = 95th)
function fft_hrw_autoscale_cb(path, val)
{
   // --- high-resolution waterfall (existing complex version) ---
   if (fft.func == fft.func_e.WF) {
      var h = fft.hrw;
      if (h.init && h.hist && h.hist_n) {
         // statistics from the histogram of recent lines (see fft_hrw_frame)
         // rather than a single-line sort: immune to per-line fluctuation and
         // to any individual bin (including the DC bin), and O(256) to read out
         var k;
         var cum = 0, noise = -255;
         for (k = 0; k < 256; k++) {
            cum += h.hist[k];
            if (cum >= 0.5 * h.hist_n) { noise = k - 255; break; }   // median
         }
         // signal = highest level sustained by >= 1 bin per line on average:
         // a real carrier is present every line so it qualifies, a noise
         // excursion reaches any given level only occasionally and does not
         var above = 0, signal = noise;
         for (k = 255; k >= 0; k--) {
            above += h.hist[k];
            if (above >= h.hist_frames) { signal = k - 255; break; }
         }
         // floor as the main waterfall autoscale (openwebrx.js waterfall_add);
         // ceiling follows the strongest sustained signal so carriers far above
         // the noise (common at high resolution) don't saturate, with the old
         // noise+30 margin as the noise-only default
         var maxdb = w3_clamp(Math.max(signal + 5, noise + 30), -170, -10);
         var mindb = w3_clamp(noise - 10, -190, -30);
         if (maxdb <= mindb) maxdb = mindb + 10;
         w3_slider_set('fft.maxdb', maxdb, 'fft_maxdb_cb');
         w3_slider_set('fft.mindb', mindb, 'fft_mindb_cb');
      }
   } else
   
   // --- simple integrate-mode autoscale ---
   if (fft.func == fft.func_e.INTEG && fft.integ_last) {
      var data = fft.integ_last;
      var n = data.length;
      var sorted = new Uint8Array(n);
      sorted.set(data);
      sorted.sort();

      // 20th percentile ≈ noise floor, 95th percentile ≈ strong signals
      var noise  = sorted[Math.floor(n * 0.20)] - 255;
      var signal = sorted[Math.floor(n * 0.95)] - 255;

      var maxdb = w3_clamp(Math.max(signal + 5, noise + 25), -170, -10);
      var mindb = w3_clamp(noise - 10, -190, -30);
      if (maxdb <= mindb) maxdb = mindb + 10;

      w3_slider_set('fft.maxdb', maxdb, 'fft_maxdb_cb');
      w3_slider_set('fft.mindb', mindb, 'fft_mindb_cb');
   }
   
	if (path) setTimeout(function() {w3_radio_unhighlight(path);}, w3_highlight_time);
}

function fft_hrw_size_cb(path, idx, first)
{
   if (first) return;
   fft.hrw_size_i = +idx;
   w3_select_value(path, idx);
   fft.hrw.init = false;      // re-setup on next audio packet
   fft_clear();
}

function fft_hrw_overlap_cb(path, idx, first)
{
   if (first) return;
   fft.hrw_overlap_i = +idx;
   w3_select_value(path, idx);
   fft.hrw.init = false;
   fft_clear();
}

function fft_hrw_decim_cb(path, idx, first)
{
   if (first) return;
   fft.hrw_decim_i = +idx;
   w3_select_value(path, idx);
   fft.hrw.init = false;      // re-setup on next audio packet
   fft_clear();
}

function fft_hrw_zoom_cb(path, idx, first)
{
   if (first) return;
   fft.hrw_zoom_i = +idx;
   w3_select_value(path, idx);
   var h = fft.hrw;
   if (h.init && Math.min(h.nbins, fft.integ_w << fft.hrw_zoom_i) != h.draw_w) {
      // zoom changes the peak-decimated backing width: full re-setup
      h.init = false;
      fft_clear();
   } else {
      fft_hrw_apply_zoom();
      fft_hrw_scale();
      fft_hrw_status();
   }
}

function fft_recv(data_raw)
{
	var firstChars = arrayBufferToStringLen(data_raw, 3);
	
	// process data sent from server/C by ext_send_msg_data()
	if (firstChars == "DAT") {
		var ba = new Uint8Array(data_raw, 4);
		var cmd = ba[0];
		var o = 1;
		var len = ba.length-1;
      var bin = ba[o];
      o++; len--;

		if (cmd == fft.cmd_e.FFT) {
			if (spec.source == spec.AUDIO) {
			   var data = new Uint8Array(data_raw, 6);
			   spectrum_update(data);
			} else {
			   if (!fft.integ_draw) return;
			   var fc, c, im;
			   
			   if (fft.func == fft.func_e.WF) {
			      fc = fft.wf_canvas;
               c = fc.ctx;
               im = fc.im;
			   } else {
               c = fft.integ_canvas.ctx;
               im = fft.integ_canvas.im;
               bin -= fft.integ_bino;
               if (bin < 0)
                  bin += fft.integ_bins;
			   }

            for (var x=0; x < fft.integ_w; x++) {
               var color = waterfall_color_index_max_min(ba[x+o], fft.maxdb, fft.mindb);
               im.data[x*4+0] = color_map_r[color];
               im.data[x*4+1] = color_map_g[color];
               im.data[x*4+2] = color_map_b[color];
               im.data[x*4+3] = 0xff;
            }
         
			   if (fft.func == fft.func_e.WF) {
               c.putImageData(im, 0, fft.actual_line);
               fft.actual_line--;
		         fft.wf1_canvas.style.top = px(fft.wf1_canvas.top++);
		         fft.wf2_canvas.style.top = px(fft.wf2_canvas.top++);

               if (fft.actual_line < 0) {
                  var h = fft.integ_h;
		            fft.wf_canvas_i ^= 1;
		            fft.wf_canvas = fft.wf_canvas_i? fft.wf2_canvas : fft.wf1_canvas;
		            fc = fft.wf_canvas;
                  fc.top = -h+1 + fft.integ_hdr;
                  fc.style.top = px(fc.top);
                  fft.actual_line = h - 1;
               }
			   } else {
               // save a copy of the current integrate line for autoscale
               if (!fft.integ_last || fft.integ_last.length != fft.integ_w)
                  fft.integ_last = new Uint8Array(fft.integ_w);
               for (var x=0; x < fft.integ_w; x++)
                  fft.integ_last[x] = ba[x+o];
            
               for (var y=0; y < fft.integ_dbl; y++) {
                  c.putImageData(im, 0, fft.integ_yo + (bin * fft.integ_dbl + y));
               }
            }
         }
		} else
		
		if (cmd == fft.cmd_e.CLEAR) {	// not currently used
			fft_clear();
		} else {
			console.log('fft_recv: DATA UNKNOWN cmd='+ cmd +' len='+ len);
		}
		
		return;
	}
	
	// process command sent from server/C by ext_send_msg() or ext_send_msg_encoded()
	var stringData = arrayBufferToString(data_raw);
	var params = stringData.substring(4).split(" ");

	for (var i=0; i < params.length; i++) {
		var param = params[i].split("=");

		if (0 && param[0] != "keepalive") {
			if (isDefined(param[1]))
				console.log('fft_recv: '+ param[0] +'='+ param[1]);
			else
				console.log('fft_recv: '+ param[0]);
		}

		switch (param[0]) {

			case "ready":
				fft_controls_setup();
				break;

			case "bins":
				fft.integ_bins = parseInt(param[1]);
				fft.integ_bino = 0;
				fft.integ_dbl = Math.floor(fft.integ_h / fft.integ_bins);
				if (fft.integ_dbl < 1) fft.integ_dbl = 1;
				fft.integ_yo = (fft.integ_h - fft.integ_dbl * fft.integ_bins) / 2;
				if (fft.integ_yo < 0) fft.integ_yo = 0;
				//console.log('fft_recv bins='+ fft.integ_bins +' dbl='+ fft.integ_dbl +' yo='+ fft.integ_yo);
				fft.integ_yo += fft.integ_hdr;
				fft.integ_draw = true;
				
				break;

			default:
				console.log('fft_recv: UNKNOWN CMD '+ param[0]);
				break;
		}
	}
}

function fft_controls_setup()
{
   console.error('fft_controls_setup');
   var data_html =
      time_display_html('fft') +

      w3_div('id-fft-data-wrap|left:150px; width:fit-content; height:200px; position:relative;',
         w3_inline('w3-valign-top/',
            w3_div('id-fft-data|width:1024px; height:200px; background-color:mediumBlue; position:relative; overflow:hidden;',
               '<canvas id="id-fft-wf1-canvas" width="1024" height="188" style="position:absolute"></canvas>',
               '<canvas id="id-fft-wf2-canvas" width="1024" height="188" style="position:absolute"></canvas>',
               // after fft canvases so on top
               '<canvas id="id-fft-integ-canvas" width="1024" height="200" style="position:absolute"></canvas>',
               w3_div('id-fft-hrw-tt w3-hide|position:absolute; z-index:2; padding:1px 4px; background-color:black; color:white; font-family:Verdana; font-size:10px; pointer-events:none;', '')
            ),
            w3_div('id-fft-peaks w3-hide|width:300px; height:200px; margin-left:8px; background-color:#1a237e; color:white; font-family:Verdana,sans-serif; font-size:10px; position:relative; overflow:hidden;',
               w3_inline('w3-halign-space-between w3-valign-center|padding:2px 4px; background-color:#0d47a1;',
                  w3_div('', '<b>Peaks</b> <span id="id-fft-peaks-count"></span>'),
                  w3_button('w3-padding-tiny w3-css-yellow w3-margin-L-8', 'Clear', 'fft_hrw_peaks_clear_cb')
               ),
               w3_div('|height:178px; overflow-y:auto; overflow-x:hidden;',
                  '<table class="fft-peaks-table"><thead><tr>' +
                     '<th></th><th class="fft-th-right">kHz</th><th class="fft-th-right">dB</th>' +
                     '<th class="fft-th-right" title="Drift since lock, in Hz">Δf Hz</th>' +
                     '<th class="fft-th-right" title="Kalman drift rate, Hz/s">ḟ Hz/s</th>' +
                     '<th></th><th></th>' +
                  '</tr></thead><tbody id="id-fft-peaks-body"></tbody></table>'
               )
            )
         )
      );

   var info_html =
      w3_div('id-fft-info|left:0px; height:280px; overflow:hidden; position:relative;',
   		'<canvas id="id-fft-info-canvas" width="256" height="280" style="position:absolute"></canvas>'
      );

   var p = ext_param();
   if (p) {
      p = p.split(',');
      p.forEach(function(a, i) {
         console.log('FFT param <'+ a +'>');
         w3_ext_param_array_match_str(fft.func_s, a, function(i) { fft.func = i; });
         w3_ext_param_array_match_str(fft.pre_s, a, function(i) { fft.pre = i; });
         var r;
         if ((r = w3_ext_param('itime', a)).match) {
            fft.itime = w3_clamp(r.num, 1, 60);
         } else
         if ((r = w3_ext_param('maxdb', a)).match) {
            fft.maxdb = w3_clamp(r.num, -170, -10);
         } else
         if ((r = w3_ext_param('mindb', a)).match) {
            fft.mindb = w3_clamp(r.num, -190, -30);
         } else
         if ((r = w3_ext_param('size', a)).match) {
            // closest available FFT size; values <= 16 are shorthand for k units (e.g. size:8 = 8192)
            var sznum = (r.num <= 16)? (r.num * 1024) : r.num;
            var best = 0;
            fft.hrw_size_v.forEach(function(sz, i) {
               if (Math.abs(sz - sznum) < Math.abs(fft.hrw_size_v[best] - sznum)) best = i;
            });
            fft.hrw_size_i = best;
         } else
         if ((r = w3_ext_param('overlap', a)).match) {
            var oi = fft.hrw_overlap_v.indexOf(r.num);
            if (oi != -1) fft.hrw_overlap_i = oi;
         } else
         if ((r = w3_ext_param('decim', a)).match) {
            var di = fft.hrw_decim_v.indexOf(r.num);
            if (di != -1) fft.hrw_decim_i = di;
         } else
         if ((r = w3_ext_param('zoom', a)).match) {
            // interpret as zoom factor (1,2,4,8,16)
            var zf = w3_clamp(r.num, 1, 16);
            fft.hrw_zoom_i = Math.round(Math.log(zf) / Math.LN2);
         } else
         if (w3_ext_param('help', a).match) {
            // delay needed due to interference with spectrum display render
            ext_help_click(true);
         }
      });
   }

	var controls_html =
		w3_div('id-fft-controls w3-text-white',
			w3_half('', '0:id-fft-controls-left 1:id-fft-controls-right',
				info_html,
				w3_divs('',
					w3_div('w3-medium w3-text-aqua', '<b>Audio FFT</b>'),
					w3_inline('w3-margin-T-8 w3-halign-space-between w3-valign-end/',
                  w3_select('w3-text-red', 'Function', '', 'fft.func', fft.func, fft.func_s, 'fft_func_cb'),
                  w3_input('w3-width-64 w3-padding-smaller', 'Integrate<br>time', 'fft.itime', fft.itime, 'fft_itime_cb'),
     					w3_button('w3-margin-T-8 w3-padding-small w3-css-yellow', 'Clear', 'fft_clear_cb')
               ),
					w3_inline('w3-margin-T-8 w3-halign-space-between w3-valign-end/',
					   w3_select('//w3-text-red w3-width-auto', 'Integrate presets', 'select', 'fft.pre', W3_SELECT_SHOW_TITLE, fft.pre_s, 'fft_pre_select_cb'),
					   w3_button('w3-padding-small w3-aqua', 'Auto scale', 'fft_hrw_autoscale_cb')
					),
					w3_div('id-fft-hrw w3-margin-T-8',
					   w3_inline('w3-halign-space-between/',
                     w3_select('w3-text-red', 'FFT', '', 'fft.hrw_size_i', fft.hrw_size_i, fft.hrw_size_s, 'fft_hrw_size_cb'),
                     w3_select('w3-text-red', 'Overlap', '', 'fft.hrw_overlap_i', fft.hrw_overlap_i, fft.hrw_overlap_s, 'fft_hrw_overlap_cb'),
                     w3_select('w3-text-red', 'Decim', '', 'fft.hrw_decim_i', fft.hrw_decim_i, fft.hrw_decim_s, 'fft_hrw_decim_cb'),
                     w3_select('w3-text-red', 'Zoom', '', 'fft.hrw_zoom_i', fft.hrw_zoom_i, fft.hrw_zoom_s, 'fft_hrw_zoom_cb')
                  ),
					   w3_inline('w3-margin-T-4 w3-halign-space-between/',
					      w3_div('id-fft-hrw-status w3-margin-T-2 w3-font-11px', '')
					   )
               ),
					w3_div('id-fft-msg-fft w3-margin-T-8',
                  w3_slider('', 'max', 'fft.maxdb', fft.maxdb, -170, -10, 1, 'fft_maxdb_cb'),
                  w3_slider('', 'min', 'fft.mindb', fft.mindb, -190, -30, 1, 'fft_mindb_cb')
               )
				)
			)
		);

	ext_panel_show(controls_html, data_html);
	fft.saved_mode = ext_get_mode();
	time_display_setup('fft');

   ext_set_controls_width_height(fft.ctrlW, fft.ctrlH);
   ext_set_data_height(fft.dataH);
   ext_set_data_width(fft.dataT_wf);

	fft.integ_canvas = w3_el('id-fft-integ-canvas');
	fft.integ_canvas.ctx = fft.integ_canvas.getContext("2d");
	fft.integ_canvas.im = fft.integ_canvas.ctx.createImageData(fft.integ_w, 1);
	// overlay must sit above the scrolling WF canvases and receive clicks
	fft.integ_canvas.style.zIndex = 2;
	fft.integ_canvas.style.cursor = 'crosshair';
	// remove first so a second controls_setup on the same canvas cannot stack handlers
	fft.integ_canvas.removeEventListener("mousedown", fft_mousedown, w3.BUBBLING);
	fft.integ_canvas.removeEventListener("mousemove", fft_hrw_tooltip, w3.BUBBLING);
	fft.integ_canvas.removeEventListener("mouseleave", fft_hrw_tooltip_leave, w3.BUBBLING);
	fft.integ_canvas.addEventListener("mousedown", fft_mousedown, w3.BUBBLING);
	fft.integ_canvas.addEventListener("mousemove", fft_hrw_tooltip, w3.BUBBLING);
	fft.integ_canvas.addEventListener("mouseleave", fft_hrw_tooltip_leave, w3.BUBBLING);

	fft.wf1_canvas = w3_el('id-fft-wf1-canvas');
	fft.wf1_canvas.ctx = fft.wf1_canvas.getContext("2d");
	fft.wf1_canvas.im = fft.wf1_canvas.ctx.createImageData(fft.integ_w, 1);

	fft.wf2_canvas = w3_el('id-fft-wf2-canvas');
	fft.wf2_canvas.ctx = fft.wf2_canvas.getContext("2d");
	fft.wf2_canvas.im = fft.wf2_canvas.ctx.createImageData(fft.integ_w, 1);

	fft.info_canvas = w3_el('id-fft-info-canvas');
	fft.info_canvas.ctx = fft.info_canvas.getContext("2d");

	// receive the network-rate, post-decompression samples for the client-side FFT waterfall
	fft.hrw.init = false;
	ext_register_audio_data_cb(fft_audio_data_cb);

	FFT_environment_changed( {resize:1} );

	fft_itime_cb('fft.itime', fft.itime);
	
	fft_clear();

	fft.update_interval = setInterval(fft_update, 1000);
	fft_func_cb('fft.func', fft.func, false);
	if (fft.pre != -1) fft_pre_select_cb('fft.pre', fft.pre, false);
	
	if (fft.func == fft.func_e.WF) {
	   ext_set_mode('iq');
	   fft.passband_mode_altered = true;
	}
}

function FFT_environment_changed(changed)
{
   //console.log(changed);
   if (changed.mode) {
      //console.log('FFT_environment_changed run='+ fft.func);
      ext_send('SET run='+ fft.run[fft.func+1]);
      // mode family may have changed (e.g. USB <-> LSB) altering the displayed range
      if (fft.func == fft.func_e.WF) fft_hrw_scale();
   }
   
   if (changed.passband && fft.func == fft.func_e.WF && fft.hrw_decim_v[fft.hrw_decim_i] > 1 &&
      !ext_is_IQ_or_stereo_curmode()) {
      // the decimated span is centered on the passband: re-mix and redraw
      fft.hrw.init = false;
      fft_clear();
   }
   
   if (changed.resize) {
      //var el = w3_el('id-fft-data-wrap');
      //if (!el) return;
      //var peaks_w = (fft.func == fft.func_e.WF)? (300 + 8) : 0;
      // NB: For large displays this causes the desired effect of data panel centering.
      // The time display remains on the right side because left is applied to id-fft-data-wrap only.
      //var width = fft.integ_w + peaks_w + kiwi.time_display_width;
      //ext_set_data_width(width);
      //var left = Math.max(0, (window.innerWidth - width) / 2);
      //console.log('FFT peaks resize left='+ left);
      //el.style.left = px(left);
      var dataT = (fft.func == fft.func_e.WF)? fft.dataT_wf : fft.dataT_integ;
      ext_set_data_width(dataT);
      ext_set_data_left('id-fft-data-wrap', dataT, {timeW:1});
   }
}

function fft_alpha()
{
	var c = fft.info_canvas.ctx;
	var xo = 64, xi = 48, y = 16, yh = 20, yi = 24, barw = 9, nbarw = 5;
	var station, freq;

	c.font = '12px Verdana';
	var ty = yh/2 + 10/2;

	for (freq = 0; freq < 4; freq++) {
		c.fillStyle = 'white';
		var txt, tx;
		txt = fft.alpha_sched[0][freq];
		tx = barw/2 - c.measureText(txt).width/2;
		c.fillText(txt, xo + xi*freq + tx, 10);
		txt = fft.alpha_sched[1][freq].toFixed(2);
		tx = barw/2 - c.measureText(txt).width/2;
		c.fillText(txt, xo + xi*freq + tx, 26);

		y = 32;
		for (var tslot = 1; tslot <= 6; tslot++) {
			if (freq == 0) {
				c.fillStyle = 'white';
				c.fillText('slot '+ tslot, 16, y + ty);
			}
			
			station = fft.alpha_sched[tslot+2][freq];
			if (station == fft_a.MULT) {
				c.fillStyle = fft.alpha_station_colors[fft_a.NOVO-1];
				c.fillRect(xo + xi*freq + (2-2-nbarw), y, nbarw, yh);
				c.fillStyle = fft.alpha_station_colors[fft_a.REVD-1];
				c.fillRect(xo + xi*freq + 2, y, nbarw, yh);
				c.fillStyle = fft.alpha_station_colors[fft_a.SEYD-1];
				c.fillRect(xo + xi*freq + (2+nbarw+2), y, nbarw, yh);
			} else
			if (station) {
				c.fillStyle = fft.alpha_station_colors[station-1];
				c.fillRect(xo + xi*freq, y, barw, yh);
			}
			y += yi;
		}
	}

	y = 192;
	c.font = '12px Verdana';
	for (station = 0; station <= 4; station++) {
		c.fillStyle = fft.alpha_station_colors[station];
		c.fillRect(xo, y, yh, barw);
		c.fillStyle = 'white';
		c.fillText(fft.alpha_stations[station], xo + yh + 4, y + barw);
		y += 16;
	}

	// draw frequency markers on FFT canvas
	c = fft.integ_canvas.ctx;
	var pxphz = fft.integ_w / ext_sample_rate();
	
	c.font = '12px Verdana';
	c.fillStyle = 'white';
	for (freq = 0; freq < 4; freq++) {
		var f_s = fft.alpha_sched[1][freq].toFixed(2);
		var f = parseFloat(f_s) * 1e3;
		fft_marker(f_s, fft.alpha_sched[2][freq], f);
	}
}

// FIXME: allow zero to indicate continuous acquire mode
function fft_itime_cb(path, val)
{
	var itime = parseFloat(val);
	if (itime < 1) itime = 1;
	itime = itime.toFixed(3);
	w3_num_cb(path, itime);
	ext_send('SET itime='+ itime);
	//console.log('itime='+ itime);
	fft_clear();
}

function fft_set_itime(itime)
{
	w3_set_value('fft.itime', itime);
	fft_itime_cb('fft.itime', itime);
}

function fft_func_cb(path, idx, first)
{
   console.log('fft_func_cb new='+ idx +' prev='+ fft.func +' first='+ first);
   if (first) return;
	idx = +idx;
	
	w3_select_value(path, idx);      // for benefit of direct calls
	fft.func = idx;
	w3_show_hide('id-fft-hrw',      fft.func == fft.func_e.WF);
	w3_show_hide('id-fft-peaks',    fft.func == fft.func_e.WF);
	FFT_environment_changed({ resize:1 });
	if (fft.func == fft.func_e.WF) {
	   fft.hrw.init = false;      // canvas width may have to change back from integrate's 1024
	   w3_attribute(fft.integ_canvas, 'title', 'click a peak to track it (Shift-click replaces selection)');
	} else {
	   // restore 1024-wide, unscaled canvases for the server-side integrate display
	   [fft.wf1_canvas, fft.wf2_canvas].forEach(function(cv) {
	      if (!cv) return;
	      if (cv.width != fft.integ_w) {
	         cv.width = fft.integ_w;
	         cv.im = cv.ctx.createImageData(fft.integ_w, 1);
	      }
	      cv.style.width = '';
	      cv.style.height = '';
	      cv.style.left = '';
	   });
	}
	fft_clear();
	if (fft.func == fft.func_e.INTEG) {
	   w3_attribute(fft.integ_canvas, 'title', 'click to align vertically');
	   if (fft.integ_canvas) fft.integ_canvas.style.cursor = '';
	}
	if (fft.func == fft.func_e.WF) {
	   if (fft.integ_canvas) fft.integ_canvas.style.cursor = 'crosshair';
	   fft_hrw_peaks_render();
	}
}

function fft_pre_select_cb(path, idx, first)
{
   //console.log('fft_pre_select_cb path='+ path +' idx='+ idx +' first='+ first);
   if (first) return;
	idx = +idx;
	fft.integ_draw = false;
	fft.pre = idx;
	var func = fft.func_e.INTEG;
	
	switch (fft.pre) {
	
	case fft.pre_none:
		fft_set_itime(10.0);
		break;
	
	case fft.pre_ALPHA:
		ext_tune(11.5, 'usb', ext_zoom.NOM_IN);
		ext_set_passband(300, 3470);
		fft.passband_mode_altered = true;
		fft_set_itime(3.6);
		break;
	
	case fft.pre_JJY40:
		ext_tune(40, 'cw', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	
	case fft.pre_RTZ:
		ext_tune(50.32, 'cwn', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	
	case fft.pre_WWVB_MSF_JJY60:
		ext_tune(60, 'cw', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	
	case fft.pre_RBU:
		ext_tune(66.35, 'cwn', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	
	case fft.pre_BPC:
		ext_tune(68.5, 'cw', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	
	case fft.pre_DCF77:
		ext_tune(77.5, 'cw', ext_zoom.NOM_IN);
		fft_set_itime(1.0);
		break;
	}

	w3_select_value(path, idx);      // for benefit of direct calls
	//console.log('fft_pre_select_cb SET func='+ func);
	fft_func_cb('fft.func', func, false);
}

function fft_maxdb_cb(path, val, complete, first)
{
   fft.maxdb = parseFloat(val);
	w3_num_cb(path, val);
	w3_set_label('WF/integrate max '+ val +' dB', path);
}

function fft_mindb_cb(path, val, complete, first)
{
   fft.mindb = parseFloat(val);
	w3_num_cb(path, val);
	w3_set_label('WF/integrate min '+ val +' dB', path);
}

function fft_clear_cb(path, val)
{
	fft_clear();
	setTimeout(function() {w3_radio_unhighlight(path);}, w3_highlight_time);
}

// hook that is called when controls panel is closed
function FFT_blur()
{
   console.log('FFT_blur');
	kiwi_clearInterval(fft.update_interval);
	ext_unregister_audio_data_cb();
   ext_send('SET run='+ fft.func_e.OFF);
	spec.need_clear_avg = true;   // remove our spectrum data from averaging buffers
   // drop peak monitors so a later open starts clean
   fft.hrw.tracks = [];
   fft.hrw.track_sel = -1;
   fft.hrw.peaks_html = '';
   fft.hrw.init = false;
   
   if (fft.passband_mode_altered)
	   ext_set_mode(fft.saved_mode);
}

// called to display HTML for configuration parameters in admin interface
function FFT_config_html()
{
   ext_config_html(fft, {'cfg':'fft', 'nav':'FFT'}, 'FFT configuration');
}

function FFT_help(show)
{
   if (show) {
      var s = 
         'Remember that on KiwiSDR the audio and waterfall channels are completely separate. ' +
         'For example you can pan the waterfall frequency without effecting the audio. ' +
         'By contrast this extension allows visualization of the <i>audio</i> channel itself by using ' +
         'an FFT, waterfall and integrator (summing waterfall) for weak signals.' +
         
         '<br><br>The waterfall function computes its FFT in the browser directly from the audio ' +
         'sample stream. The FFT size (hence frequency resolution), FFT overlap (time resolution) ' +
         'and display zoom are selectable. Use IQ mode for the full bandwidth centered on the ' +
         'tuned frequency and the best resolution (IQ audio is never compressed). ' +
         'When there are more FFT bins than display pixels each pixel shows the strongest bin ' +
         '(so narrow carriers are never lost); increase the zoom to see the full resolution. ' +
         'A frequency scale is drawn above the waterfall and hovering the mouse shows ' +
         'frequency and level. Click near a peak to monitor it in the Peaks table to the ' +
         'right (precise frequency with sub-bin interpolation, level, Δf in <b>Hz</b> = drift from ' +
         'the initial lock, and ḟ in <b>Hz/s</b> = Kalman drift-rate estimate). Retuning clears the peak list. ' +
         'Shift-click replaces the selected row; up to 16 peaks can be ' +
         'tracked. The <i>Auto scale</i> button sets the max/min sliders from the current ' +
         'signal statistics.' +
         
         '<br><br>The status line shows the resulting bin width and update rate ' +
         '(from FFT size, overlap and decimation). Large size or decimation slows the ' +
         'waterfall; raise overlap to compensate. If it says <i>N:1 shown</i>, there are ' +
         'more bins than display pixels and each column shows the strongest of N bins; ' +
         'zoom in for a 1:1 view.' +
         
         '<br><br>The <i>Decim</i> menu decimates the sample stream ahead of the FFT (zoom FFT): ' +
         'the displayed span shrinks by the decimation factor and the resolution improves by ' +
         'the same factor without a larger FFT. E.g. IQ mode, FFT 16k, decim 32: span 375 Hz ' +
         'centered on the tuned frequency at ~0.023 Hz/bin &mdash; sub-Hz MW carrier work. ' +
         'In IQ mode the span is centered on the tuned frequency. In USB/LSB/CW modes it is ' +
         'centered on the <i>passband center</i>: drag the passband (or use a /pb URL suffix) ' +
         'to steer the zoomed span.' +
         
         '<br><br>URL parameters: <br>' +
         w3_text('w3-wrap|color:orange', 'itime:<i>num</i> &nbsp; maxdb:<i>num</i> &nbsp; mindb:<i>num</i> &nbsp; ' +
            'size:<i>num</i> &nbsp; overlap:<i>num</i> &nbsp; decim:<i>num</i> &nbsp; zoom:<i>num</i>') +
         '<br> Non-numeric values are those appearing in their respective menus. <br>' +
         'Keywords are case-insensitive and can be abbreviated. <br>' +
         'So for example these are valid: <br>' +
         '<i>ext=fft,integ,itime:5</i> &nbsp;&nbsp; ' +
         '<i>ext=fft,water,min:-130,max:-40,size:16,overlap:4</i> &nbsp;&nbsp; <i>ext=fft,alpha</i> <br>' +
         '(<i>size</i> values &le; 16 mean k units, e.g. size:16 = 16384) <br>' +
         '<br>' +
         'Clicking on integrate display will restart it such that the click-point is ' +
         'moved to top of the display (i.e. vertical timing can be realigned).';

      confirmation_show_scrolling_content('Audio FFT help', s, 610, 350);
   }
   return true;
}
