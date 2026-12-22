// Opt-in experiments for tables that need a stimulus, peripheral model or wiring repair.
// Keep the ordinary export available for reproducing the original problems.
'use strict';
const assert = require('node:assert/strict');

// Duration in seconds and the signals to show when opening a lab with --netlist.
const scopes = {
    m02l04: '20m in out', 'm05l11-5': '1m inp out', m06l09: '1m nout1 nout2',
    m08l01: '4u vco lf2', m08l03: '4m output demod', m08l06: '40u out_buf a0 a1',
    m08l07: '2m in out', m08l08: '16u cap q out', m09l04: '10m thr out',
    m12l14: '2m vcc out', m12l15: '500m steps=500 inp ina_out adc_in',
    m13l01: '100u vout', 'm13l01-2': '1m vout gate', 'm13l01-3': '200u vout',
    m13l04: '30u drain vout', m14l06: '45u sw out', m14l09: '1m out',
    m14l10: '40m v1 v2 v3', 'm14l12-2': '100m gate rail',
    m15l03: '1m cell_pos p_pos cs', m15l04: '100 bat bat_term',
    m17l02: '1m in hold out', m17l17: '2u vcm cmp', m18l04: '4m inp hp_in',
    m20l02: '60n clk_in receiver_in', m20l05: '8.68u txdata rxout',
    m20l06: '3u canh2 canl2 rxd2', m20l08: '2u mosi miso',
    m20l09: '10n dp_rx dn_rx out', m22l04: '30u N2 N4',
    m22l05: '500u N3 N2', m23l06: '2 out1 out',
};

function prepare(id, lines, rows, magnitude) {
    const parts = new Map(lines.map(s => [s.split(' ')[0], s]));
    const notes = [];
    const note = s => notes.push(s);
    const take = key => {
        const line = parts.get(key);
        assert(line, id + ': missing ' + key);
        parts.delete(key);
        return line;
    };
    function add(...list) {
        for (const line of list) {
            const key = line.split(' ')[0];
            assert(!parts.has(key), id + ': duplicate ' + key);
            parts.set(key, line);
        }
    }
    function change(key, old, value) {
        const line = take(key);
        assert.equal(line.split(old).length, 2, id + ': unexpected ' + line);
        add(line.replace(old, value));
    }
    function replace(line, ...list) {
        assert.equal(take(line.split(' ')[0]), line, id);
        add(...list);
    }
    function capIC(key) {
        const [,v] = /initial condition ([\d.]+) V/.exec(rows.find(r => r[0] === key)[2]);
        add(take(key) + ' IC=' + v);
        note('Precharged ' + key + ' at ' + v + ' V. Measure in transient.');
    }

    // A coupled pair as two leakage inductances and a magnetizing branch.
    // Connect the dotted ends first.
    if (['m13l04', 'm14l06', 'm22l05'].includes(id)) {
        const [,a,b,coupling] = take(id === 'm13l04' ? 'K' : 'K1').split(' ');
        const [,p,q,l1] = take(a).split(' ');
        const [,s,t,l2] = take(b).split(' ');
        const k = Number(coupling), lp = magnitude(l1), ls = magnitude(l2);
        assert(k > 0 && k < 1 && lp > 0 && ls > 0);
        add([a,p,'pri',lp*(1-k)].join(' '), [b,s,'sec',ls*(1-k)].join(' '),
            ['Lmag','pri',q,k*lp].join(' '), ['Xk','pri',q,'sec',t,'TRANSFORMER',Math.sqrt(ls/lp)].join(' '));
        note('Coupled pair via leakage and magnetizing inductors. K=' + k + ', primary ' + l1 + ', secondary ' + l2 + '.');
    }
    switch (id) {
    case 'm02l04':
        replace('XCOMP in ref out 0 LM311','Ecmp drive 0 in ref 10000','Xcmp drive out 0 OPEN_DRAIN_DRIVER');
        note('Inverting open collector with 10 ohm sink and the table feedback network.');
        break;
    case 'm05l11-5':
        add('Cdom s2out 0 1n');
        note('Add 1 nF from the differential-stage output to ground.');
        change('Q5','s2out vee','s2out emit5');
        add('RE5 emit5 vee 9.53k');
        change('VINP','AC 1m','SIN(0 1m 1k) AC 1m');
        note('Modified experiment. Add 9.53k emitter degeneration to Q5 for about 1.5 mA, excite with a 1 kHz tone. The original circuit overloads Q5.');
        break;
    case 'm08l01':
        replace('XOR1 s_ref vco pd_out XOR_GATE','Eref ref5 0 ref 0 5','Xpd ref5 vco pd5 XOR_GATE','Epd pd_out 0 pd5 0 0.2');
        replace('XVCO1 control_lf2 vco VCO','XVCO1 lf2 vco 0 VCO 15MEG 10MEG');
        note('Restore ref and lf2 pin names. Scale XOR input and output between 1 and 5 V. Square VCO, 15 MHz + 10 MHz/V.');
        break;
    case 'm08l03':
        replace('XSW_MOD 0 mod_p mod_n clk DPDT_SWITCH','Xmp input 0 mod_p clk SPDT_SWITCH','Xmn 0 input mod_n clk SPDT_SWITCH');
        replace('XSW_DEMOD amp_out amp_out_n demod demod_n clk DPDT_SWITCH','Xdp amp_out amp_out_n demod clk SPDT_SWITCH','Xdn amp_out_n amp_out demod_n clk SPDT_SWITCH');
        change('E_AMP_N','mod_n 100','mod_n -100');
        note('Restore the input pin and Unicode minus on complementary gain. Each changeover is a pair of driven SPDT contacts.');
        break;
    case 'm08l06':
        replace('Xmux out ch0 ch1 ch2 ch3 a0 a1 vdd vss 4_1_MULTIPLEXER',
            'Xlo ch1 ch0 lo a0 SPDT_SWITCH','Xhi ch3 ch2 hi a0 SPDT_SWITCH','Xsel hi lo out a1 SPDT_SWITCH');
        note('Three ideal changeovers. No charge injection or rail limiting.');
        break;
    case 'm08l07':
        change('Vreset','PULSE(0 5 0 1n 1n 10u 5m)','PULSE(5 0 10u 1n 1n 4.99m 5m)');
        note('Assert reset at the operating point, release after 10 us.');
        break;
    case 'm08l08':
    case 'm09l04':
        change('XFF1','S setq reset_rstq','setq rstq');
        note('Restore S and R pin names. Active-high reset-priority SR latch sampled once per time step.');
        break;
    case 'm12l14':
        replace('XU1 inp fb out vcc OP_AMP_PSRR_MODELLED','Eerr err inp vcc bias 100u','Vbias bias 0 DC 5','Eamp out 0 err fb 100000');
        change('VCC','AC 1','SIN(5 1 1k) AC 1');
        note('Illustrative 80 dB input-referred PSRR and 100k open-loop gain. Restore 5 V bias. Check at 1 kHz.');
        break;
    case 'm12l15': {
        // The current lesson already supplies both ideal gain stages. Only
        // older tables need the INA128 subcircuit and its gain resistor.
        if (parts.has('EGAIN1') && parts.has('EGAIN2') && !parts.has('XINA')) {
            note('Use the two ideal gain stages from the table. Observe the input and both outputs over five cycles.');
            break;
        }
        const rg = magnitude(take('RG').split(' ')[3]);
        assert(rg > 0 && Number.isFinite(rg), id + ': invalid gain resistor');
        replace('XINA in1_f in2_f ina_out 0 rg1 rg2 vcc vee INA128',
            'Eina ina_out 0 in1_f in2_f ' + (1+50000/rg), 'Rbias1 inp 0 10MEG','Rbias2 inn 0 10MEG');
        note('Ideal INA gain computed at export from 1 + 50k/RG. Matched 10 Mohm bias returns. No gain bandwidth or saturation.');
        break;
    }
    case 'm13l01':
        replace('XLDO vin vout 0 LDO_REGULATOR','Vldo reg 0 DC 3.3','Rout reg vout 100m');
        note('Load-step approximation only. 3.3 V at 5 V input and 100 mohm output impedance. No line regulation or loop dynamics.');
        break;
    case 'm13l01-3':
        add('Vreg reg 0 DC 5','Rout reg vout 100m');
        note('Added bench supply. Original table contains only a capacitor and a current sink. Assume 5 V and 100 mohm for the missing regulator.');
        break;
    case 'm13l04':
        change('M1','W=10u','W=10m');
        add('Coss drain 0 100p','Dbody 0 drain DIODE');
        note('Assume power switch W/L 10000, body diode and 100 pF output capacitance. Unclamped leakage spikes are model dependent.');
        break;
    case 'm14l06':
        add('Coss sw 0 100p');
        note('Add 100 pF switch capacitance. Retain the written dot polarity and snubber wiring.');
        break;
    case 'm14l09':
        replace('Xreg in out ilim LDO_WITH_CURRENT_LIMIT',
            'Vset ilim 0 DC 1', 'Glim 0 out ilim 0 ' + (10000 / magnitude(parts.get('Rilim').split(' ')[3])));
        note('Current-limit branch only. Program 1 A at 10k, computed at export. Valid below compliance.');
        break;
    case 'm14l10':
        for (let n=1; n<=3; n++) {
            replace('Xreg'+n+' vin en'+n+' v'+n+' pgood'+n+' REGULATOR',
                'Xreg'+n+' vin 0 v'+n+' en'+n+' SPDT_SWITCH','Epg'+n+' pgood'+n+' 0 v'+n+' 0 1');
        }
        note('5 V pass stages, 2.5 V enable, buffered power good. Delays come from the actual RC networks.');
        break;
    case 'm14l12-2':
        capIC('C1');
        change('M1','W=10u','W=100m');
        add('Rleak rail 0 10MEG');
        note('Use 10 Mohm rail leakage and a power NMOS with W/L 100000 for the low-resistance switch.');
        break;
    case 'm15l03':
        replace('Xprot cell_pos 0 gate_d gate_c cs PROTECTION_IC',
            'Vlo lo 0 DC 2.5','Vhi hi 0 DC 4.25','Euv uv 0 lo cell_pos 10000','Eov ov 0 cell_pos hi 10000',
            'Xuv cell_pos 0 gate_d uv SPDT_SWITCH','Xov cell_pos 0 gate_c ov SPDT_SWITCH');
        for (const m of ['Mdsg','Mchg']) change(m,'W=10u','W=1');
        add('DbodyD p_mid cell_pos DIODE','DbodyC p_mid p_pos DIODE');
        note('Voltage protection only. Assume 2.5 / 4.25 V trip and milliohm pass MOSFETs. Measure shunt voltage, no overcurrent latch.');
        break;
    case 'm15l04':
        capIC('Cbat');
        change('Icharge','DC 1','PULSE(0 1 0 1u 1u 12000 24000)');
        add('Rself bat 0 10MEG');
        note('Switch charging on after initialization. 10 Mohm leakage, constant-current interval only.');
        break;
    case 'm17l02':
        change('XU1','hold 0 out','hold out out');
        add('Rleak hold 0 10MEG');
        note('Reconnect the output as a follower, assume 10 Mohm hold leakage.');
        break;
    case 'm17l17':
        change('Vb3','DC 5','PWL(0 0 1u 0 1.01u 5)');
        add('Vrst rst 0 PWL(0 5 500n 0)','Xrst vcm 0 rst ANALOG_SWITCH');
        note('Discharge the common plate, release reset, then switch the MSB to the written code.');
        break;
    case 'm18l04':
        replace('XAMP inp fb out vcc vee AUDIO_OP_AMP','Eaudio out 0 inp fb 100000');
        note('Linear audio stage with 100k open-loop gain. Use within supply and current limits.');
        break;
    case 'm20l02':
        replace('XDRV clk_in driver_out vcc 0 LINE_DRIVER','Edrv buf 0 clk_in 0 1','Rdrv buf driver_out 25');
        note('Buffered clock with the specified 25 ohm driver.');
        break;
    case 'm20l05':
        for (const key of ['TA','TB']) add(take(key) + ' IC=2.5');
        replace('XTX txdata de lineA_tx lineB_tx 0 vcc RS_485_DRIVER','Einv inv 0 vcc txdata 1',
            'Xena txdata a de 0 IDEAL_SWITCH','Xenb inv b de 0 IDEAL_SWITCH','Ra a lineA_tx 30','Rb b lineB_tx 30');
        replace('XRX lineA_rx lineB_rx re rxout 0 vcc RS_485_RECEIVER','Edif dif 0 lineA_rx lineB_rx 1000',
            'Xdec vcc 0 dec dif SPDT_SWITCH','Xoe 0 dec rxout re SPDT_SWITCH');
        note('Complementary driver with 30 ohms per leg, enabled differential receiver. Disabled output pulled low.');
        break;
    case 'm20l06':
        for (const key of ['TH','TL']) add(take(key) + ' IC=2.5');
        add('Vmid mid 0 DC 2.5','Vhi hi 0 DC 3.5','Vlo lo 0 DC 1.5');
        for (const n of ['1','2']) {
            const h = 'canh'+n, l = 'canl'+n;
            replace('X'+n+' txd'+n+' rxd'+n+' '+h+' '+l+' vcc 0 CAN_TRANSCEIVER',
                'Een'+n+' en'+n+' 0 vcc txd'+n+' 1',
                'Xh'+n+' hi '+h+' en'+n+' 0 IDEAL_SWITCH','Xl'+n+' lo '+l+' en'+n+' 0 IDEAL_SWITCH',
                'Rh'+n+' mid '+h+' 30k','Rl'+n+' mid '+l+' 30k','Ed'+n+' dif'+n+' 0 '+h+' '+l+' 3',
                'Xr'+n+' 0 vcc rxd'+n+' dif'+n+' SPDT_SWITCH');
        }
        note('Dominant 3.5/1.5 V drive. Recessive high impedance with weak 2.5 V bias and differential sensing.');
        break;
    case 'm20l08':
        change('VCLK','0 45p 45p 22.5n 45n','25n 45p 45p 24.955n 50n');
        change('VMOSI','0 95p 95p 47.5n 95n','0 95p 95p 49.905n 100n');
        add('Xclk 0 clk gated cs SPDT_SWITCH');
        for (let n=1; n<=4; n++) {
            let [,input,output] = take('X'+n).split(' ');
            for (let k=1;k<=4;k++) {
                const q = k===4 ? output : 'd'+n+'q'+k;
                add('Xs'+n+k+' '+input+' gated bit'+n+k+' '+q+' SHIFT2 3.3');
                input = q;
            }
        }
        note('Follow the written timing exercise (first rise 25 ns, 50 ns period, 32 clocks), overriding the 45 ns table. Four rising-edge 8-bit registers.');
        break;
    case 'm20l09':
        for (const key of ['TP','TN']) add(take(key) + ' IC=1.2');
        replace('XTX data dp_tx dn_tx vcc 0 LVDS_DRIVER','Vcm cm 0 DC 1.2','Vhalf half 0 DC 1.65',
            'Gtx dn_tx dp_tx data half 0.00212121212','Rp cm dp_tx 100k','Rn cm dn_tx 100k');
        replace('XRX dp_rx dn_rx out vcc 0 LVDS_RECEIVER','Edif dif 0 dp_rx dn_rx 100','Xrx vcc 0 out dif SPDT_SWITCH');
        note('Steer +/-3.5 mA with weak 1.2 V common-mode bias into the written termination. Differential slicer.');
        break;
    case 'm22l04':
        add('.option electrical_only','Rmov mov_mid 0 100MEG','Rtvs tvs_mid 0 100MEG');
        note('Electrical response only. No pulse-energy or thermal ratings supplied for surge components.');
        note('Extra 100 Mohm shunts from the clamp midpoints to ground in this variant.');
        break;
    case 'm22l05':
        change('Vnoise','AC 1','SIN(0 1 10k) AC 1');
        note('10 kHz differential tone for a time-domain spot check.');
        break;
    case 'm23l06':
        replace('X1 inap inan 0 out1 INSTRUMENTATION_AMPLIFIER','Eina out1 0 inap inan 1');
        note('Ideal unity-gain instrumentation amplifier. Common-mode rejection is ideal.');
        break;
    }
    if (scopes[id]) add('.scope ' + scopes[id]);
    return {notes, elements: [...parts.values()]};
}
module.exports = prepare;
module.exports.scopes = scopes;
