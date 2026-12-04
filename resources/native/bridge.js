(() => {
    'use strict';
    const backend = window.__JUCE__?.backend;
    if (!backend) return;
    // Request IDs restart on navigation. A completion from another document
    // must not resolve a newly reused ID. This is correlation, not authentication.
    const session = window.crypto?.randomUUID?.() ?? (window.crypto?.getRandomValues
        ? Array.from(window.crypto.getRandomValues(new Uint32Array(4)),value=>value.toString(16).padStart(8,'0')).join('')
        : `${Date.now().toString(36)}-${Math.random().toString(36).slice(2)}-${Math.random().toString(36).slice(2)}`);
    let sequence = 0;
    // Explicit delivery contract for callers that must distinguish a refusal from
    // an unknown outcome. dispatched=true means the invoke reached the native
    // transport, so a missing reply is NOT proof that native did not admit the
    // request. dispatched=false is a local send/serialization failure.
    const failure = (message,code,dispatched,requestId,cause) => {
        const error = new Error(message);
        if (cause !== undefined) error.cause = cause;
        error.aionTransport = Object.freeze({code,dispatched,requestId});
        return error;
    };
    const pending = new Map();
    backend.addEventListener('__juce__complete', message => {
        const entry = pending.get(message.promiseId);
        if (!entry) return;
        let payload = message.result;
        if (typeof payload === 'string') {
            if (!payload.startsWith('aion-json-v1:')) return;
            try {
                const bytes = Uint8Array.from(atob(payload.slice(13)), byte => byte.charCodeAt(0));
                payload = JSON.parse(new TextDecoder('utf-8', {fatal:true}).decode(bytes));
            } catch {
                // Without a decoded session this completion cannot be assigned
                // to this document. Keep the pending request and its deadline.
                return;
            }
        }
        if (payload?._aionSession !== session) return;
        // Keep the established object envelope for downstream document-local
        // completion observers (including exact-receipt diagnostics).
        message.result = payload;
        const {_aionSession, ...result} = payload;
        try {
            const decode=object=>{for(const effect of ['arp','delay','reverb','dusk','zigZ','griz'])if(typeof object?.[effect]==='string')object[effect]=JSON.parse(object[effect]);};
            decode(result);if(Array.isArray(result.tracks))for(const track of result.tracks)decode(track);
        } catch {
            // The completion arrived, but its payload could not be trusted. Native
            // may still have admitted the request, so this is an unknown outcome,
            // not a native refusal.
            pending.delete(message.promiseId); clearTimeout(entry.timer);
            entry.reject(failure('Invalid native Arp payload','reply',true,message.promiseId));return;
        }
        pending.delete(message.promiseId); clearTimeout(entry.timer); entry.resolve(result);
    });
    window.AionNative = Object.freeze({
        protocol: 1,
        request(payload) {
            if (!payload || typeof payload !== 'object' || Array.isArray(payload)) return Promise.reject(new Error('Expected one request object'));
            if (pending.size >= 128) return Promise.reject(new Error('Native request queue is full'));
            const id = ++sequence;
            return new Promise((resolve, reject) => {
                const timer = setTimeout(() => {
                    pending.delete(id);
                    reject(failure('Native request timed out','timeout',true,id));
                }, 5000);
                pending.set(id, {resolve, reject, timer, id});
                try {
                    backend.emitEvent('__juce__invoke', {name: 'aionRequest', params: [{...payload, _aionSession: session}], resultId: id});
                } catch (error) {
                    // Failed serialization/transport never owns an in-flight slot.
                    pending.delete(id); clearTimeout(timer);
                    reject(failure(error?.message ?? 'Native request could not be sent','send',false,id,error));
                }
            });
        }
    });
    window.addEventListener('pagehide', () => {
        for (const entry of pending.values()) {clearTimeout(entry.timer); entry.reject(failure('Editor closed','closed',true,entry.id));}
        pending.clear();
    });
    document.addEventListener('DOMContentLoaded', () => {
        document.querySelectorAll('button,input,select,textarea').forEach(element => element.disabled = true);
    });
})();
