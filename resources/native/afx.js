// SPDX-License-Identifier: AGPL-3.0-only
// File-defined effect (.afx) presentation. This file never implements DSP and
// never invents a control: every label, range, step and default comes from the
// accepted native descriptor list, and every edit is one `afx` request through
// the same owner the CLI and the native picker use. File text is opaque: values
// reach the DOM through textContent/attributes, and only a strictly validated
// #hex color is ever used as CSS.
(() => {
    'use strict';
    const safeColor = value => typeof value === 'string' && /^#[0-9a-fA-F]{3,8}$/.test(value) ? value : '#4fd';
    const number = value => typeof value === 'number' && Number.isFinite(value) ? value : 0;
    // The native descriptors are float32; strip binary noise (0.050000000745)
    // before handing a range its step, so max stays reachable and the displayed
    // control is the value the file declared.
    const tidy = value => Number(number(value).toPrecision(7));
    const format = (value, step) => {
        const decimals = step > 0 && step < 0.1 ? 3 : 2;
        return Number(value).toFixed(decimals);
    };
    window.AionAfxUI = ({ rpc, current, notify, generation }) => {
        let alive = true, module = null, title = null, enabledBox = null, trackSelect = null;
        let effectSelect = null, statusLine = null, controlsHost = null;
        let selectedId = null, track = 0, fingerprint = '', legendKey = '';
        const inputs = new Map();
        let inFlight = false, desired = null, pendingEdit = null, lastError = '';
        let retries = 0;
        let importLine = null, importCaption = null;
        let decisionBox = null, decisionText = null, decisionSelect = null;
        let decisionConfirm = null, decisionCancel = null;
        let decisionKey = '', decisionRendered = null;
        let decisionAccepted = ''; // One bounded retired owner, until projection catches up.
        const decisionPending = new Set();
        const container = document.getElementById('fx-controls-container');

        const effects = () => Array.isArray(current()?.afx) ? current().afx : [];
        const selected = () => {
            const list = effects();
            return list.find(effect => effect.id === selectedId) || list[0] || null;
        };
        const stateFor = (effect) => Array.isArray(effect?.tracks) ? effect.tracks[track] : null;

        const setStatus = text => { if (statusLine) statusLine.textContent = text; };

        function build(effect) {
            if (module) { module.remove(); module = null; }
            inputs.clear();
            if (!effect || !container) return;
            module = document.createElement('div');
            module.className = 'retro-module';
            module.id = 'native-afx-module';
            const header = document.createElement('div');
            header.className = 'module-header';
            title = document.createElement('span');
            title.id = 'native-afx-title';
            // One effect selector: the accepted registry is the only catalog.
            effectSelect = document.createElement('select');
            effectSelect.id = 'native-afx-effect';
            effectSelect.setAttribute('aria-label', 'Imported .afx effect');
            effectSelect.addEventListener('change', () => {
                selectedId = effectSelect.value;
                fingerprint = '';
                update();
            });
            header.append(effectSelect, title);
            const label = document.createElement('label');
            enabledBox = document.createElement('input');
            enabledBox.type = 'checkbox';
            enabledBox.id = 'native-afx-enabled';
            label.append(enabledBox, document.createTextNode(' ON'));
            header.append(label);
            module.append(header);
            const content = document.createElement('div');
            content.className = 'module-content';
            const row = document.createElement('div');
            row.style.cssText = 'display:flex;gap:8px;align-items:center;flex-wrap:wrap';
            trackSelect = document.createElement('select');
            trackSelect.id = 'native-afx-track';
            trackSelect.setAttribute('aria-label', 'AFX loop target');
            for (let i = 0; i < 20; ++i) trackSelect.add(new Option(`Loop ${i + 1}`, String(i)));
            statusLine = document.createElement('span');
            statusLine.id = 'native-afx-status';
            statusLine.style.cssText = 'font-size:10px;color:#4fd';
            row.append(trackSelect, statusLine);
            content.append(row);
            controlsHost = document.createElement('div');
            controlsHost.id = 'native-afx-controls';
            controlsHost.style.cssText = 'display:grid;grid-template-columns:1fr 1fr;gap:12px;margin-top:6px';
            const list = Array.isArray(effect.parameterList) ? effect.parameterList : [];
            for (const parameter of list) {
                if (!parameter || typeof parameter.name !== 'string' || !parameter.name) continue;
                const line = document.createElement('div');
                line.style.cssText = 'display:flex;align-items:center;font-size:9px';
                const text = document.createElement('label');
                text.textContent = String(parameter.label || parameter.name);
                text.style.cssText = 'width:64px;color:#888;overflow:hidden;text-overflow:ellipsis;white-space:nowrap';
                text.htmlFor = 'native-afx-' + parameter.name;
                const input = document.createElement('input');
                input.type = 'range';
                input.id = 'native-afx-' + parameter.name;
                input.min = tidy(parameter.min);
                input.max = tidy(parameter.max);
                input.step = tidy(parameter.step) > 0 ? tidy(parameter.step) : 0.01;
                input.value = tidy(parameter.default);
                input.dataset.nativeControl = 'true';
                input.title = String(parameter.label || parameter.name);
                input.style.cssText = 'width:100%;min-width:20px;margin:8px 4px';
                const shown = document.createElement('span');
                shown.style.cssText = 'width:48px;text-align:right';
                const edit = window.AionMidiSliderEdit ? new window.AionMidiSliderEdit(input) : null;
                input.addEventListener('input', () => { shown.textContent = format(input.value, input.step); queueEdit(); });
                // Double-click resets to the FILE's accepted default, never a
                // guessed center or the backend default.
                input.addEventListener('dblclick', () => {
                    input.value = tidy(parameter.default);
                    shown.textContent = format(input.value, input.step);
                    queueEdit();
                });
                inputs.set(parameter.name, { input, shown, parameter, edit });
                line.append(text, input, shown);
                controlsHost.append(line);
            }
            content.append(controlsHost);
            module.append(content);
            container.append(module);
            enabledBox.addEventListener('change', queueEdit);
            trackSelect.addEventListener('change', () => {
                track = Number(trackSelect.value) || 0;
                const effect = selected();
                renderValues(effect);
                // This target can differ from the one awaiting a receipt.
                // Never capture the previous loop's ON state in its next edit.
                const state = stateFor(effect);
                if (state) enabledBox.checked = !!state.enabled;
            });
            module.addEventListener('keydown', event => event.stopPropagation());
            module.addEventListener('click', event => event.stopPropagation());
            // Custom MIDI learn is not part of this slice: an AFX control must
            // never reach the mapping context-menu handler.
            module.addEventListener('contextmenu', event => event.stopPropagation());
            // A new panel must show its own state even while a different
            // effect has an outstanding edit and ordinary refresh is fenced.
            renderValues(effect);
            const state = stateFor(effect);
            if (state) enabledBox.checked = !!state.enabled;
        }

        function renderValues(effect) {
            const state = stateFor(effect);
            if (!state || !state.values) return;
            for (const [name, control] of inputs) {
                if (control.edit?.dragging) continue;
                const value = tidy(state.values[name] ?? control.parameter.default);
                if (document.activeElement !== control.input) control.input.value = value;
                control.shown.textContent = format(value, control.input.step);
            }
        }

        function queueEdit() {
            const effect = selected();
            if (!effect || !generation()) return;
            const state = stateFor(effect);
            if (!state) return;
            const values = {};
            for (const [name, control] of inputs) values[name] = Number(control.input.value);
            desired = {
                operation: 'afx', action: 'set', id: effect.id, track,
                values, enabled: enabledBox ? !!enabledBox.checked : !!state.enabled,
                // Leave two observed callbacks of scheduling lead. The native
                // owner still chooses the fresh clock and validates the edit.
                offset: Math.min(32768, Math.max(1, 2 * Math.max(1,
                    number(current()?.frame) - number(current()?.hostTransport?.callbackFrame)))),
                generation: generation(), expiresAt: Date.now() + 4000
            };
            retries = 0;
            send();
        }

        function settleEdit(request, reason = '') {
            pendingEdit = null;
            inFlight = false;
            // Unsent coalesced work still belongs to the gesture's original
            // owner. A terminal lifecycle rejection must not retarget it to a
            // new take/registry just because the next RPC captures fresh native
            // ownership. Independent targets and newer generations may proceed.
            if (desired && (desired.generation !== generation() ||
                reason === 'cancelled' ||
                (reason === 'stale_track' && desired.track === request.track) ||
                (reason === 'stale_identity' && desired.id === request.id) ||
                (reason === 'AFX edit superseded; inspect native state' &&
                    desired.id === request.id && desired.track === request.track))) desired = null;
            if (reason) {
                if ((reason === 'past_deadline' || reason === 'transaction_pending') && retries < 2 && !desired) {
                    ++retries;
                    desired = { ...request, expiresAt: Date.now() + 4000 };
                } else {
                    lastError = reason;
                    setStatus(lastError.toUpperCase());
                    if (reason !== 'transaction_pending') notify(lastError);
                }
            } else {
                retries = 0;
                lastError = '';
            }
            if (alive && desired) send();
        }

        async function send() {
            if (inFlight || !desired) return;
            const request = desired;
            desired = null;
            inFlight = true;
            setStatus('APPLYINGâ€¦');
            try {
                const reply = await rpc(request);
                if (!alive) return;
                if (reply.ok && reply.afxStatus === 'queued' && Number.isSafeInteger(reply.requestId)) {
                    pendingEdit = { request, id: reply.requestId };
                    return; // Admission is not the audio receipt.
                }
                settleEdit(request, reply.ok ? '' : String(reply.error || 'AFX edit refused'));
            } catch (error) {
                if (alive) settleEdit(request, error.message || 'AFX edit failed');
            }
        }

        // D2.3 import feedback. The native message owner is the only authority:
        // this renders its bounded, sequence-owned stage as plain text in the
        // existing FX-bundle area, so a first-import refusal is visible before
        // any generated panel exists. File text never becomes markup or CSS.
        const importText = value => typeof value === 'string'
            ? value.replace(/[\u0000-\u001f\u007f]/g, ' ').slice(0, 160) : '';
        function importFeedbackCaption() {
            // These are the native snapshot's public wire fields. Do not rely
            // on a fixture-only nested object that the bridge never publishes.
            const snapshot = current();
            const feedback = snapshot && {
                serial: snapshot.afxImportSerial, stage: snapshot.afxImportStage,
                generation: snapshot.afxImportGeneration, request: snapshot.afxImportRequest,
                reason: snapshot.afxImportReason, effect: snapshot.afxImportEffect,
                letter: snapshot.afxImportLetter
            };
            if (!feedback || !Number.isSafeInteger(feedback.serial)) return '';
            const stage = String(feedback.stage || '');
            // A pending stage from another audio generation is obsolete: the
            // native owner retires it, and the page must not claim it either.
            if ((stage === 'choosing' || stage === 'queued' || stage === 'needs_decision') &&
                Number(feedback.generation) !== Number(generation())) return '';
            const effect = importText(feedback.effect);
            const reason = importText(feedback.reason);
            const letter = importText(feedback.letter);
            if (stage === 'choosing') return 'CHOOSING .AFX FILE...';
            if (stage === 'queued') return effect ? `IMPORT QUEUED: ${effect}` : 'IMPORT QUEUED...';
            if (stage === 'ready') return `IMPORTED${effect ? ' ' + effect : ''}${letter ? ' (' + letter + ')' : ''}`;
            if (stage === 'refused') return `IMPORT REFUSED${reason ? ': ' + reason : ''}`;
            if (stage === 'cancelled') return 'IMPORT CANCELLED';
            if (stage === 'needs_decision') {
                const owner = `${Number(current()?.afxDecisionSerial)}|${Number(current()?.afxDecisionGeneration)}|${Number(current()?.afxDecisionToken)}`;
                if (owner === decisionAccepted) return '';
                const requested = importText(current()?.afxDecisionRequested);
                return `LETTER IN USE${requested ? ': ' + requested : ''} - CHOOSE A FREE LETTER`;
            }
            return '';
        }
        function renderImportFeedback() {
            if (!importLine) return;
            const caption = importFeedbackCaption();
            if (caption === importCaption) return;
            importCaption = caption;
            importLine.textContent = caption;
            importLine.hidden = !caption;
        }
        // D2.4: the pending single-effect letter decision. The native owner
        // publishes only bounded availability text; this renders plain options
        // and sends one explicit confirmation with the decision serial.
        function renderDecision() {
            if (!decisionBox) return;
            const snapshot = current();
            const active = !!(snapshot && snapshot.afxDecisionActive) &&
                snapshot.afxImportStage === 'needs_decision' &&
                Number(snapshot.afxDecisionGeneration) === Number(generation());
            if (!active) {
                decisionBox.hidden = true; decisionBox.style.display = 'none';
                decisionKey = ''; decisionRendered = null; return;
            }
            const letters = (String(snapshot.afxDecisionLetters || '')
                .toUpperCase().replace(/[^A-Z]/g, '')).slice(0, 26);
            if (!letters) {
                decisionBox.hidden = true; decisionBox.style.display = 'none';
                decisionKey = ''; decisionRendered = null; return;
            }
            const effect = importText(snapshot.afxDecisionEffect) || 'effect';
            const requested = importText(snapshot.afxDecisionRequested);
            const suggested = importText(snapshot.afxDecisionSuggested);
            const serial = Number(snapshot.afxDecisionSerial);
            const decisionGeneration = Number(snapshot.afxDecisionGeneration);
            const token = Number(snapshot.afxDecisionToken);
            const ownerKey = `${serial}|${decisionGeneration}|${token}`;
            // RPC acknowledgement can precede the next polling snapshot. Do not
            // resurrect a decision the native owner has already retired.
            if (ownerKey === decisionAccepted) {
                decisionBox.hidden = true; decisionBox.style.display = 'none';
                decisionKey = ''; decisionRendered = null; return;
            }
            const key = `${ownerKey}|${letters}|${suggested}|${effect}`;
            if (key !== decisionKey) {
                decisionKey = key;
                decisionText.textContent = `FREE LETTER FOR ${effect} (REQUESTED ${requested || '?'}):`;
                decisionSelect.replaceChildren();
                for (const letter of letters) {
                    const option = document.createElement('option');
                    option.value = letter;
                    option.textContent = letter;
                    decisionSelect.append(option);
                }
                // The planner's suggestion is the default explicit choice; any
                // other still-free letter remains selectable.
                decisionSelect.value = letters.includes(suggested) ? suggested : letters[0];
            }
            // Bind the next gesture to this exact rendered decision, including
            // the stable chooser token. A newer snapshot may not be substituted
            // later at dispatch.
            decisionRendered = { serial, generation: decisionGeneration, token, key, ownerKey };
            decisionBox.hidden = false;
            decisionBox.style.display = 'flex';
            const busy = decisionPending.has(key);
            decisionSelect.disabled = busy;
            decisionConfirm.disabled = busy || !decisionSelect.value;
            decisionCancel.disabled = busy;
        }
        async function confirmDecision() {
            if (!alive) return;
            const owned = decisionRendered;
            if (!owned || decisionKey !== owned.key || decisionPending.has(owned.key)) return;
            const letter = String(decisionSelect?.value || '').toUpperCase();
            if (!/^[A-Z]$/.test(letter)) { notify('Choose a free chain letter'); return; }
            const requestKey = owned.key;
            decisionPending.add(requestKey);
            renderDecision();
            let accepted = false;
            try {
                const reply = await rpc({ operation: 'afx', action: 'confirmLetter', letter,
                    decision: owned.serial, token: owned.token, generation: owned.generation,
                    expiresAt: Date.now() + 4000 });
                if (!reply.ok) throw Error(reply.error || 'Letter confirmation refused');
                accepted = true;
            } catch (error) {
                // Only a completion that still owns the rendered controls may
                // report; a reply for replaced decision A cannot notify for B.
                if (alive && decisionKey === requestKey) notify(error.message || 'Letter confirmation failed');
            } finally {
                decisionPending.delete(requestKey);
                if (alive && decisionKey === requestKey) {
                    if (accepted) {
                        decisionAccepted = owned.ownerKey;
                        decisionBox.hidden = true; decisionBox.style.display = 'none';
                        decisionKey = ''; decisionRendered = null;
                    } else {
                        renderDecision(); update();
                    }
                }
            }
        }
        async function cancelDecision() {
            if (!alive) return;
            const owned = decisionRendered;
            if (!owned || decisionKey !== owned.key || decisionPending.has(owned.key)) return;
            const requestKey = owned.key;
            decisionPending.add(requestKey);
            renderDecision();
            let accepted = false;
            try {
                // Scoped cancel: the native owner validates this decision's
                // serial/token/generation before touching anything. It can never
                // retire a newer decision.
                const reply = await rpc({ operation: 'afx', action: 'cancel',
                    decision: owned.serial, token: owned.token, generation: owned.generation,
                    expiresAt: Date.now() + 4000 });
                if (!reply.ok) throw Error(reply.error || 'Import cancellation refused');
                accepted = true;
            } catch (error) {
                if (alive && decisionKey === requestKey) notify(error.message || 'Import cancellation failed');
            } finally {
                decisionPending.delete(requestKey);
                if (alive && decisionKey === requestKey) {
                    if (accepted) {
                        decisionAccepted = owned.ownerKey;
                        decisionBox.hidden = true; decisionBox.style.display = 'none';
                        decisionKey = ''; decisionRendered = null;
                    } else {
                        renderDecision(); update();
                    }
                }
            }
        }

        function updateLegend() {
            const legend = document.getElementById('fxChainLegend');
            if (!legend) return;
            const list = effects();
            const key = list.map(effect => `${effect.letter}|${effect.name}|${effect.color}`).join(';');
            if (key === legendKey) return;
            legendKey = key;
            legend.replaceChildren();
            for (const effect of list) {
                const item = document.createElement('span');
                item.className = 'chain-legend-item';
                item.style.cssText = 'margin-right:10px;white-space:nowrap';
                item.style.color = safeColor(effect.color);
                item.textContent = `${String(effect.letter)} = ${String(effect.name)} (file)`;
                item.title = 'File-defined effect route';
                legend.append(item);
            }
        }

        function update() {
            if (!alive) return;
            // Import progress is independent of a generated panel: the first
            // refusal or letter decision must be visible while the registry is
            // still empty.
            renderImportFeedback();
            renderDecision();
            if (pendingEdit) {
                const state = current(), pending = pendingEdit;
                if (state?.generation !== pending.request.generation)
                    settleEdit(pending.request, 'Audio generation changed');
                else if (state.afxLastValueRequest === pending.id && !state.afxPendingValue)
                    settleEdit(pending.request, state.afxValueStatus === 'ready' ? '' : String(state.afxValueStatus));
                else if (state.afxLastValueRequest > pending.id)
                    settleEdit(pending.request, 'AFX edit superseded; inspect native state');
            }
            const effect = selected();
            updateLegend();
            if (!effect) {
                if (module) { module.remove(); module = null; inputs.clear(); }
                selectedId = null;
                return;
            }
            const nextFingerprint = [effect.id, effect.letter, effect.instance, effect.color,
                (effect.parameterList || []).map(p => `${p.name}:${p.min}:${p.max}:${p.step}:${p.default}`).join(',')].join('|');
            if (!module || effect.id !== selectedId || nextFingerprint !== fingerprint) {
                selectedId = effect.id;
                fingerprint = nextFingerprint;
                build(effect);
            }
            const state = stateFor(effect);
            title.textContent = `${String(effect.name)} (${String(effect.letter)})`;
            const list = effects();
            if (effectSelect.options.length !== list.length ||
                [...effectSelect.options].some((option, index) => option.value !== list[index].id)) {
                effectSelect.replaceChildren();
                for (const item of list) {
                    const option = document.createElement('option');
                    option.value = String(item.id);
                    option.textContent = `${String(item.name)} (${String(item.letter)})`;
                    effectSelect.append(option);
                }
            }
            effectSelect.value = String(effect.id);
            module.style.borderColor = safeColor(effect.color);
            trackSelect.value = String(track);
            if (state) {
                if (!inFlight && !current()?.afxPendingValue) enabledBox.checked = !!state.enabled;
                enabledBox.disabled = !current()?.audioReady;
                // While a scheduled edit is awaiting its audio receipt the
                // committed value is still the old one; never snap the control
                // back under the user's hand.
                if (!inFlight && !current()?.afxPendingValue) renderValues(effect);
            }
            if (inFlight) setStatus('APPLYINGâ€¦');
            else if (current()?.afxPendingValue) setStatus('APPLYINGâ€¦');
            else if (lastError) setStatus(String(lastError).toUpperCase());
            else if (current()?.afxLastStatus) setStatus(`NATIVE ${String(current().afxLastStatus).toUpperCase()}`);
        }

        function ensureImportLine() {
            if (importLine) return importLine;
            // One bounded text line in the existing .AFX import area (not the
            // generated panel, which may not exist yet).
            const section = document.querySelector('.fx-bundle-section') ||
                document.querySelector('#mod-chain');
            if (!section) return null;
            importLine = document.createElement('div');
            importLine.id = 'native-afx-import';
            importLine.className = 'native-afx-import-status';
            importLine.setAttribute('role', 'status');
            importLine.setAttribute('aria-live', 'polite');
            importLine.style.cssText = 'font-size:10px;color:#4fd;margin-top:6px;overflow-wrap:anywhere';
            importLine.hidden = true;
            decisionBox = document.createElement('div');
            decisionBox.id = 'native-afx-decision';
            decisionBox.style.cssText = 'display:none;gap:6px;align-items:center;margin-top:6px;font-size:10px;color:#fd4;flex-wrap:wrap';
            decisionBox.hidden = true;
            decisionText = document.createElement('span');
            decisionText.id = 'native-afx-decision-text';
            decisionSelect = document.createElement('select');
            decisionSelect.id = 'native-afx-letter';
            decisionSelect.setAttribute('aria-label', 'Free custom chain letter');
            decisionConfirm = document.createElement('button');
            decisionConfirm.type = 'button';
            decisionConfirm.id = 'native-afx-confirm-letter';
            decisionConfirm.className = 'std-btn btn-green';
            decisionConfirm.textContent = 'CONFIRM';
            decisionCancel = document.createElement('button');
            decisionCancel.type = 'button';
            decisionCancel.id = 'native-afx-cancel-letter';
            decisionCancel.className = 'std-btn btn-orange';
            decisionCancel.textContent = 'CANCEL';
            decisionBox.append(decisionText, decisionSelect, decisionConfirm, decisionCancel);
            decisionSelect.addEventListener('change', () => {
                const busy = decisionRendered ? decisionPending.has(decisionRendered.key) : false;
                decisionConfirm.disabled = busy || !decisionSelect.value;
            });
            decisionConfirm.addEventListener('click', confirmDecision);
            decisionCancel.addEventListener('click', cancelDecision);
            section.append(importLine, decisionBox);
            return importLine;
        }

        function bindImport() {
            // The original ASCII import button posts a native chooser; the hidden
            // browser file input is disabled so no second, unbounded file path
            // (CSP-blocked inline handler) can be reached.
            ensureImportLine();
            const button = document.querySelector('#mod-chain button[onclick*="loadFxFile"]');
            if (button) {
                button.removeAttribute('onclick');
                button.dataset.nativeControl = 'true';
                button.disabled = false;
                button.addEventListener('click', async () => {
                    const g = generation();
                    if (!g) { notify('Audio is not ready'); return; }
                    button.disabled = true;
                    try {
                        const reply = await rpc({ operation: 'afx', action: 'choose', enabled: false,
                            generation: g, expiresAt: Date.now() + 4000 });
                        if (!reply.ok) throw Error(reply.error || 'Import refused');
                        setStatus('CHOOSE A FILE');
                    } catch (error) { notify(error.message || 'Import failed'); }
                    finally { setTimeout(() => { if (alive) button.disabled = false; }, 400); }
                });
            }
            const input = document.getElementById('loadFxFile');
            if (input) input.disabled = true;
        }

        bindImport();
        window.addEventListener('pagehide', () => { alive = false; if (module) module.remove(); });
        return { update, select(id) { selectedId = id; fingerprint = ''; } };
    };
})();
