(function () {
  "use strict";

  function heavy(e) {
    return e.speed > .8 || e.damage >= 11 || ["charge", "uppercut", "slam", "counter"].includes(e.skill);
  }

  // A sweep can catch several opponents in one tick. Play the strongest contact once.
  function smashCue(events) {
    let cue = null;
    for (const e of events) {
      if (e.type === "fall") {
        if (e.stocks <= 0) return "out";
        cue = "launch";
      } else if (e.type === "hit" && cue !== "launch" && cue !== "heavy") {
        cue = heavy(e) ? "heavy" : "hit";
      } else if (e.type === "block" || e.type === "counter") {
        cue ??= "block";
      }
    }
    return cue;
  }

  function createSmashSound(context) {
    const punches = [], plates = [], metal = [], rumble = [];
    async function load(bank, name, offset = 0) {
      try {
        const bytes = Uint8Array.from(atob(SMASH_SAMPLES[name]), c => c.charCodeAt(0));
        const buffer = await context.decodeAudioData(bytes.buffer);
        bank.push({buffer, offset});
      } catch {
        // The filtered noise layers also work before loading or without Vorbis.
      }
    }
    // Kenney, CC0. Trim the different lead-ins so the transients meet the hit flash.
    const ready = Promise.all([
      load(punches, "impactPunch_heavy_000", .019), load(punches, "impactPunch_heavy_001", .015),
      load(punches, "impactPunch_heavy_002", .012), load(plates, "impactPlate_heavy_000"),
      load(plates, "impactPlate_heavy_002"), load(metal, "impactMetal_light_001"),
      load(rumble, "lowFrequency_explosion_001", .038)
    ]);
    const voices = new Set();
    let mix, last = -Infinity, lastFall = -Infinity;
    const noise = context.createBuffer(1, context.sampleRate, context.sampleRate);
    const data = noise.getChannelData(0);
    for (let i = 0; i < data.length; i++) data[i] = Math.random() * 2 - 1;

    function voice(buffer, start, duration, level, {offset, rate = 1, attack = .003, band}) {
      const source = context.createBufferSource(), gain = context.createGain();
      source.buffer = buffer;
      source.playbackRate.value = rate;
      gain.gain.setValueAtTime(0, start);
      gain.gain.linearRampToValueAtTime(level, start + attack);
      if (band) {
        const filter = context.createBiquadFilter();
        filter.type = "bandpass";
        filter.frequency.setValueAtTime(band[0], start);
        filter.frequency.exponentialRampToValueAtTime(band[1], start + attack + (duration - attack) * .35);
        source.connect(filter).connect(gain);
        gain.gain.exponentialRampToValueAtTime(.0001, start + duration);
      } else {
        source.connect(gain);
        gain.gain.linearRampToValueAtTime(0, start + duration);
      }
      gain.connect(mix);
      source.onended = () => voices.delete(source);
      voices.add(source);
      source.start(start, offset);
      source.stop(start + duration);
    }

    function play(events, at = context.currentTime, playerSeat) {
      const cue = smashCue(events);
      if (!cue) return;
      const fall = cue === "out" || cue === "launch";
      if (at - (fall ? lastFall : last) < .065) return;
      const level = at - last < .14 ? .72 : 1;
      last = at;
      if (fall) lastFall = at;

      if (!mix) {
        mix = context.createGain();
        mix.connect(context.destination);
      }
      const hurt = !fall && playerSeat != null && events.some(e => e.type === "hit" && e.target === playerSeat);
      const pitch = (.94 + Math.random() * .12) * (hurt ? .84 : 1);
      function air(delay, duration, volume, attack, from, to) {
        voice(noise, at + delay, duration, level * volume,
          {offset: Math.random() * .3, attack, band: [from * pitch, to * pitch]});
      }
      function impact(bank, delay, rate, volume, duration) {
        if (!bank.length) {
          air(delay, duration, volume * 5, .005, 210 * rate, 65 * rate);
          return;
        }
        const sample = bank.shift();
        bank.push(sample);
        voice(sample.buffer, at + delay, duration, level * volume, {offset: sample.offset, rate: rate * pitch});
      }

      if (fall) {
        const out = cue === "out";
        air(0, out ? .58 : .43, .32, .045, 1850, 260);
        air(.048, .43, .22, .067, 780, 210);
        impact(punches, .058, out ? .81 : 1.08, .135, .245);
        if (out) {
          impact(plates, .068, .74, .11, .26);
          impact(rumble, .095, .88, .155, .55);
        }
      } else if (cue === "block") {
        impact(plates, 0, 1.13, .18, .18);
        impact(metal, .004, .72, .07, .16);
        air(0, .115, .22, .005, 3300, 1200);
      } else if (cue === "hit") {
        impact(punches, 0, 1.32, .155, .17);
        air(0, .045, hurt ? .16 : .23, .002, 1900, 670);
        air(.01, .12, .17, .017, 550, 220);
      } else {
        const {skill} = events.find(e => e.type === "hit" && heavy(e));
        if (skill === "slam") {
          impact(punches, 0, .91, .16, .26);
          impact(rumble, .008, 1.25, .125, .31);
          air(0, .12, .24, .003, 1350, 440);
          air(.019, .22, .21, .019, 590, 130);
        } else if (skill === "uppercut") {
          impact(punches, 0, 1.2, .19, .24);
          air(0, .065, .24, .002, 1050, 1500);
          air(.013, .24, .22, .04, 720, 3850);
        } else {
          impact(punches, 0, 1.03, .185, .27);
          if (skill === "charge" || skill === "counter") impact(plates, .004, 1.6, .065, .1);
          air(0, .075, hurt ? .2 : .29, .002, 2900, 760);
          air(.008, .22, .245, .016, 1350, 420);
        }
      }
    }
    function stop() {
      last = lastFall = -Infinity;
      const now = context.currentTime;
      mix?.gain.setTargetAtTime(0, now, .002);
      mix = null;
      for (const source of voices) source.stop(now + .01);
      voices.clear();
    }
    return {ready, play, stop};
  }

  function player(button) {
    if (!window.AudioContext) return null;
    let context, sound, enabled = true;
    try { enabled = localStorage.getItem("smash-replay-sound") !== "off"; } catch {}

    function unlock() {
      if (!enabled) return;
      try {
        context ??= new window.AudioContext();
        if (context.state === "suspended") context.resume().catch(() => {});
        sound ??= createSmashSound(context);
      } catch {
        enabled = false;
        button.hidden = true;
      }
    }
    function play(events, playerSeat) {
      if (enabled && context?.state === "running" && !document.hidden)
        sound.play(events, context.currentTime, playerSeat);
    }
    function stop() { sound?.stop(); }
    function render() {
      button.textContent = enabled ? "音效开" : "音效关";
      button.setAttribute("aria-pressed", String(enabled));
    }
    button.hidden = false;
    button.onclick = () => {
      enabled = !enabled;
      if (enabled) unlock();
      else stop();
      render();
      try { localStorage.setItem("smash-replay-sound", enabled ? "on" : "off"); } catch {}
    };
    render();
    for (const type of ["pointerdown", "pointerup", "keydown"])
      window.addEventListener(type, unlock, {capture: true});
    document.addEventListener("visibilitychange", () => { if (document.hidden) stop(); });
    window.addEventListener("pagehide", stop);
    return {play, stop};
  }

  window.SmashSound = {smashCue, createSmashSound, player};
})();
