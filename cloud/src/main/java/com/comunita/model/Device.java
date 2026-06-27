package com.comunita.model;

import com.fasterxml.jackson.annotation.JsonIgnoreProperties;

import java.util.List;

@JsonIgnoreProperties(ignoreUnknown = true)
public class Device {
    public int node;
    public String type;
    public float cap_kwp;
    public List<String> res;
    public List<String> proto;
}
