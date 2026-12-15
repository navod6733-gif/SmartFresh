package com.smartfresh;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.junit.jupiter.api.Test;
import org.springframework.beans.factory.annotation.Autowired;
import org.springframework.boot.test.context.SpringBootTest;
import org.springframework.boot.test.autoconfigure.web.servlet.AutoConfigureMockMvc;
import org.springframework.test.web.servlet.MockMvc;
import java.time.LocalDate;
import java.time.ZoneId;
import java.util.Map;
import static org.springframework.test.web.servlet.request.MockMvcRequestBuilders.*;
import static org.springframework.test.web.servlet.result.MockMvcResultMatchers.*;
@SpringBootTest(properties={"spring.datasource.url=jdbc:h2:mem:sf_test;MODE=MySQL;DATABASE_TO_LOWER=TRUE;DB_CLOSE_DELAY=-1","spring.datasource.username=sa","spring.datasource.password=","smartfresh.simulation=true"}) @AutoConfigureMockMvc
class WorkflowTest {
 @Autowired MockMvc mvc; @Autowired ObjectMapper json;
 String auth(String email)throws Exception{var res=mvc.perform(post("/api/auth/register").contentType("application/json").content(json.writeValueAsString(Map.of("name","Test","email",email,"password","test-pass-123")))).andExpect(status().isOk()).andReturn();return "Bearer "+json.readTree(res.getResponse().getContentAsString()).get("token").asText();}
 @Test void completeSimulation()throws Exception{
   String token=auth("workflow@example.test");var state=json.readTree(mvc.perform(get("/api/state").header("Authorization",token)).andExpect(status().isOk()).andReturn().getResponse().getContentAsString());long container=state.path("containers").get(0).path("id").asLong();var today=LocalDate.now(ZoneId.of("Asia/Colombo"));var food=Map.of("name","Oats","category","Grains","container_id",container,"purchase_date",today.toString(),"expiry_date",today.plusDays(1).toString(),"initial_g",500,"low_g",100,"kcal",389);long fid=json.readTree(mvc.perform(post("/api/food").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(food))).andExpect(status().isOk()).andReturn().getResponse().getContentAsString()).path("id").asLong();
   mvc.perform(post("/api/food").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(food))).andExpect(status().isConflict());
   mvc.perform(post("/api/simulate/environment").header("Authorization",token).contentType("application/json").content("{\"temperature\":29,\"humidity\":68}")).andExpect(status().isOk());
   long cmd=json.readTree(mvc.perform(post("/api/dispense/now").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(Map.of("food_id",fid,"grams",50)))).andExpect(status().isOk()).andReturn().getResponse().getContentAsString()).path("id").asLong();
   mvc.perform(post("/api/dispense/"+cmd+"/simulate").header("Authorization",token)).andExpect(status().isConflict());
   state=json.readTree(mvc.perform(get("/api/state").header("Authorization",token)).andExpect(status().isOk()).andExpect(jsonPath("$.foods[0].current_g").value(450.0)).andExpect(jsonPath("$.movements[0].kind").value("consumed")).andReturn().getResponse().getContentAsString());long mid=state.path("movements").get(0).path("id").asLong();
   mvc.perform(get("/api/state").header("Authorization",token)).andExpect(jsonPath("$.movements[0].kind").value("consumed"));
   mvc.perform(get("/api/nutrition").header("Authorization",token)).andExpect(status().isOk()).andExpect(jsonPath("$.today.kcal").value(194.5)).andExpect(jsonPath("$.today.missing_entries.protein").value(1));
   mvc.perform(get("/api/catalog?q=oats").header("Authorization",token)).andExpect(status().isOk()).andExpect(jsonPath("$.items[0].name").value("Oats, dry"));
   long expiredSlot=state.path("containers").get(1).path("id").asLong();
   var expiredFood=Map.of("name","Expired rice","category","Grains","container_id",expiredSlot,"purchase_date",today.minusDays(3).toString(),"expiry_date",today.minusDays(1).toString(),"initial_g",100,"low_g",10,"kcal",365);
   long expiredId=json.readTree(mvc.perform(post("/api/food").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(expiredFood))).andExpect(status().isOk()).andReturn().getResponse().getContentAsString()).path("id").asLong();
   mvc.perform(post("/api/dispense/now").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(Map.of("food_id",expiredId,"grams",10)))).andExpect(status().isConflict());
   mvc.perform(post("/api/simulate/weight").header("Authorization",token).contentType("application/json").content(json.writeValueAsString(Map.of("food_id",expiredId,"grams",90)))).andExpect(status().isOk());
   mvc.perform(get("/api/state").header("Authorization",token)).andExpect(status().isOk()).andExpect(jsonPath("$.movements[0].kind").value("discarded"));
   mvc.perform(get("/api/nutrition").header("Authorization",token)).andExpect(status().isOk()).andExpect(jsonPath("$.today.kcal").value(194.5));
   mvc.perform(get("/api/lookup/barcode/12345678").header("Authorization",token)).andExpect(status().isNotFound());
   String other=auth("other@example.test");mvc.perform(get("/api/state").header("Authorization",other)).andExpect(jsonPath("$.foods.length()").value(0));mvc.perform(delete("/api/food/"+fid).header("Authorization",other)).andExpect(status().isNotFound());
 }
}
