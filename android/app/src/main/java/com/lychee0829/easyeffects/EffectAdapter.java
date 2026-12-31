package com.lychee0829.easyeffects;

import android.content.Context;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import androidx.annotation.NonNull;
import androidx.recyclerview.widget.RecyclerView;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.switchmaterial.SwitchMaterial;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Effect rows for the main screen: enable switch, name/category, reorder arrows, open page. */
final class EffectAdapter extends RecyclerView.Adapter<EffectAdapter.Holder> {
    interface Listener {
        void onStateChanged();
        void onOpen(String id);
    }

    private final Context ctx;
    private final JSONObject meta;
    private final JSONObject state;
    private final Listener listener;
    private final Map<String, JSONObject> byId = new HashMap<>();
    private final List<String> order = new ArrayList<>();

    EffectAdapter(Context ctx, JSONObject meta, JSONObject state, Listener listener) {
        this.ctx = ctx;
        this.meta = meta;
        this.state = state;
        this.listener = listener;
        JSONArray effects = meta.optJSONArray("effects");
        if (effects != null) {
            for (int i = 0; i < effects.length(); i++) {
                JSONObject e = effects.optJSONObject(i);
                if (e != null) {
                    byId.put(e.optString("id", ""), e);
                }
            }
        }
        JSONArray o = state.optJSONArray("order");
        if (o != null) {
            for (int i = 0; i < o.length(); i++) {
                String id = o.optString(i);
                if (byId.containsKey(id) && !order.contains(id)) {
                    order.add(id);
                }
            }
        }
    }

    @Override
    public int getItemCount() {
        return order.size();
    }

    @NonNull
    @Override
    public Holder onCreateViewHolder(@NonNull ViewGroup parent, int viewType) {
        View v = LayoutInflater.from(ctx).inflate(R.layout.item_effect, parent, false);
        return new Holder(v);
    }

    @Override
    public void onBindViewHolder(@NonNull Holder holder, int position) {
        final String id = order.get(position);
        final JSONObject em = byId.get(id);
        JSONObject es = state.optJSONObject("effects");
        final JSONObject effectState = es != null ? es.optJSONObject(id) : null;

        String name = em != null ? em.optString("name", id) : id;
        String category = em != null ? em.optString("category", "") : "";
        String description = em != null ? em.optString("description", "") : "";
        holder.nameText.setText(Tr.t(ctx, name));
        String cat = Tr.t(ctx, category);
        String desc = Tr.t(ctx, description);
        if (!cat.isEmpty() && !desc.isEmpty()) {
            holder.categoryText.setText(cat + " · " + desc);
        } else if (!desc.isEmpty()) {
            holder.categoryText.setText(desc);
        } else {
            holder.categoryText.setText(cat);
        }

        boolean bypass = effectState != null && UiUtil.readBool(effectState.opt("bypass"), false);
        holder.bypassBadge.setText(Tr.t(ctx, "Bypass"));
        holder.bypassBadge.setVisibility(bypass ? View.VISIBLE : View.GONE);

        holder.effectSwitch.setOnCheckedChangeListener(null);
        holder.effectSwitch.setChecked(effectState != null && UiUtil.readBool(effectState.opt("enabled"), false));
        holder.effectSwitch.setOnCheckedChangeListener((buttonView, isChecked) -> {
            try {
                JSONObject effects = state.optJSONObject("effects");
                JSONObject es2 = effects != null ? effects.optJSONObject(id) : null;
                if (es2 != null) {
                    es2.put("enabled", isChecked);
                    listener.onStateChanged();
                }
            } catch (JSONException ignored) {
            }
        });

        holder.upButton.setText("\u2191");
        holder.downButton.setText("\u2193");
        holder.upButton.setContentDescription(Tr.t(ctx, "Move up"));
        holder.downButton.setContentDescription(Tr.t(ctx, "Move down"));
        holder.upButton.setEnabled(position > 0);
        holder.downButton.setEnabled(position < order.size() - 1);
        holder.upButton.setOnClickListener(v -> {
            int p = holder.getBindingAdapterPosition();
            if (p != RecyclerView.NO_POSITION) {
                move(p, -1);
            }
        });
        holder.downButton.setOnClickListener(v -> {
            int p = holder.getBindingAdapterPosition();
            if (p != RecyclerView.NO_POSITION) {
                move(p, 1);
            }
        });
        holder.itemView.setOnClickListener(v -> listener.onOpen(id));
    }

    private void move(int position, int delta) {
        int target = position + delta;
        JSONArray arr = state.optJSONArray("order");
        if (arr == null || position < 0 || target < 0 || position >= arr.length() || target >= arr.length()) {
            return;
        }
        String a = arr.optString(position);
        String b = arr.optString(target);
        try {
            arr.put(position, b);
            arr.put(target, a);
        } catch (org.json.JSONException e) {
            return;
        }
        if (position < order.size() && target < order.size()) {
            Collections.swap(order, position, target);
        }
        listener.onStateChanged();
        notifyDataSetChanged();
    }

    static final class Holder extends RecyclerView.ViewHolder {
        final SwitchMaterial effectSwitch;
        final TextView nameText;
        final TextView categoryText;
        final TextView bypassBadge;
        final MaterialButton upButton;
        final MaterialButton downButton;

        Holder(View itemView) {
            super(itemView);
            effectSwitch = itemView.findViewById(R.id.effectSwitch);
            nameText = itemView.findViewById(R.id.nameText);
            categoryText = itemView.findViewById(R.id.categoryText);
            bypassBadge = itemView.findViewById(R.id.bypassBadge);
            upButton = itemView.findViewById(R.id.upButton);
            downButton = itemView.findViewById(R.id.downButton);
        }
    }
}
