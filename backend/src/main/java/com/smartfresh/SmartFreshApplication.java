package com.smartfresh;
import org.springframework.boot.SpringApplication;
import org.springframework.boot.autoconfigure.SpringBootApplication;
@SpringBootApplication public class SmartFreshApplication { public static void main(String[] args){ java.util.TimeZone.setDefault(java.util.TimeZone.getTimeZone("Asia/Colombo")); SpringApplication.run(SmartFreshApplication.class,args); } }
